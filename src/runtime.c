/* Liner notes: a native C BBS inspired by RTBBS. No legacy ASM/ABI emulation. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_limits.h"
#include "runtime_options.h"
#include "runtime_presentation.h"
#include "runtime_site.h"
#include "runtime_transfer.h"
#include "connection_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include "board.h"
#include "app_limits.h"
#include "userlog.h"
#include "session.h"
#include "session_io.h"
#include "ssh_transport.h"
#include "doors.h"
#include "door_lock.h"
#include "vault_worker.h"
#include "terminal.h"
#include "zmodem_host.h"
#include "members.h"
#include "runtime_socket.h"
#include "runtime_io.h"
#include "runtime_poll.h"
#include "runtime_peers.h"
#include "runtime_report.h"
#include "runtime_services.h"
#include "runtime_completion.h"
#include "runtime_zmodem.h"
#include "runtime_door.h"
#include "runtime_channel.h"
#include "runtime_interactive.h"
#ifdef _WIN32
#include <windows.h>
static uint64_t now_ms(void) {
    return GetTickCount64();
}
#else
#include <time.h>
static uint64_t now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
#endif

/* Owned by serve for one event loop. Both listeners use the same station
 * defaults, UI registry, shutdown schedule and transfer sequence. */
typedef struct {
    RuntimePeers *peers;
    const RuntimeSessionDefaults defaults;
    const SessionUiConfig *ui;
    RuntimeTransferLauncher launcher;
    ConnectionShutdown shutdown;
} RuntimeSessions;

typedef struct {
    RuntimeSocket plain;
    LnSshServer *ssh;
} RuntimeListeners;

static volatile sig_atomic_t stopping;
static int record_failed;
static void stop(int sig) {
    (void)sig;
    stopping = 1;
}
/* Probe before allocating a full request. The worker copies it on enqueue. */
static int save_disconnect_preferences(const Session *s) {
    if (!session_disconnect_preferences(s, NULL)) {
        return 1;
    }
    BoardRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        fprintf(stderr, "disconnect preferences: allocation failed\n");
        return 0;
    }
    session_disconnect_preferences(s, q);
    int queued = board_save_disconnect(q);
    if (!queued) {
        fprintf(stderr, "disconnect preferences: queue failed\n");
    }
    free(q);
    return queued;
}

typedef enum { RECORDS_OK, PREFERENCES_FAILED, JOURNAL_FAILED } DisconnectRecords;

/* Preserve the identity for both recording paths. A journal failure takes
 * precedence even if saving preferences has already failed. */
static DisconnectRecords finish_session_records(const Connection *c) {
    const SessionCore *core = &c->app.core;
    if (core->id) {
        board_conference_session(core->slot, 0, 0, 0);
    }
    int saved = save_disconnect_preferences(&c->app);
    /* Close only a registered connection. Leave the journal for recovery
     * if the final account update fails. */
    if (c->userlog_registered && (!userlog_update(core->slot, core->user, now_ms()) ||
                                  !userlog_disconnect(core->slot, now_ms()))) {
        fprintf(stderr, "userlog: disconnect write failed\n");
        return JOURNAL_FAILED;
    }
    return saved ? RECORDS_OK : PREFERENCES_FAILED;
}

/* The attached slot owns the original socket even on a partial start.
 * SSH owns its duplicate. Keep the slot occupied until disposal is complete. */
static void drop(Connection *c) {
    if (c->fd == RUNTIME_SOCKET_INVALID) {
        return;
    }
    DisconnectRecords records = finish_session_records(c);
    if (records != RECORDS_OK) {
        record_failed = 1;
    }
    if (records == JOURNAL_FAILED) {
        stopping = 1;
    }
    runtime_door_stop(c);
    runtime_transfer_stop(&c->transfer);
    vault_worker_session(c->app.core.slot, c->app.core.id, 0);
    ln_ssh_free(c->ssh);
    c->ssh = NULL;
    runtime_socket_close(c->fd);
    session_dispose(&c->app);
    terminal_dispose(&c->terminal);
    runtime_io_dispose(&c->io);
    runtime_peers_release(c);
}

static int ssh_authenticate(void *context, const char *name, const char *proof, int key) {
    Connection *c = context;
    BoardRequest *q = calloc(1, sizeof(*q));
    if (!q)
        return 0;
    q->ssh_auth_request = 1;
    q->op = key ? BOARD_SSH_KEY : 'a';
    snprintf(q->username, sizeof(q->username), "%s", name);
    snprintf(q->password, sizeof(q->password), "%s", proof);
    c->app.core.now = now_ms();
    return session_submit_owned(&c->app, q) == SESSION_OPERATION_ACCEPTED;
}

static unsigned online(void *context) {
    const Connection *c = context;
    return c->owner->occupied;
}

static RuntimeZmodemRoute zroute_request(const Session *session, int generation, const char *line) {
    BoardRequest q;
    if (!session_transfer_helper_request(session, generation, line, &q)) {
        return RUNTIME_ZMODEM_REJECTED;
    }
    return board_submit(&q) ? RUNTIME_ZMODEM_QUEUED : RUNTIME_ZMODEM_BUSY;
}

/* The poll preparation loop owns teardown. Never release the slot here:
 * a failed step must skip both the idle check and the next log update. */
static int advance_application(Connection *c, uint64_t now, int allow_input,
                               RuntimeTransferLauncher *launcher) {
    if (c->app.connection.door) {
        return runtime_door_advance(c, now, allow_input);
    }
    if (c->app.connection.zmodem) {
        return runtime_zmodem_advance(c, now, allow_input, launcher, zroute_request);
    }
    return runtime_interactive_advance(c, now, allow_input);
}

/* Reuse one worker result. Committed effects survive requester disconnect and
 * must reach their recipients before the originating session sees the reply. */
static void drain_board_results(const RuntimeServices *services) {
    static SessionAccountEpochs account_epochs;
    BoardResult completion;
    board_completion_drain();
    while (board_poll(&completion)) {
        runtime_complete_result(services, &account_epochs, &completion);
    }
}

static int queue_time_notice(Connection *c, SessionNotice notice) {
    char message[900];
    return session_notice(&c->app, notice, 0, 0, 0, message, sizeof(message)) &&
           runtime_interactive_write(c, message, strlen(message));
}

/* Sample busy activity once before any worker or transfer can finish. Even a
 * session with a suspended idle timer is subject to the hard time limit. */
static int check_session_time(Connection *c, const ConnectionPolicy *policy, uint64_t now) {
    ConnectionState state = runtime_connection_state(c);
    ConnectionTime check = connection_time_check(policy, &c->clock, &state, now);
    c->app.connection.session_limit_at = check.limit_at;
    ConnectionDecision decision = check.decision;
    if (decision == CONNECTION_DROP) {
        return 0;
    }
    if (decision == CONNECTION_WARNING || decision == CONNECTION_GRACE) {
        SessionNotice notice =
            decision == CONNECTION_GRACE ? SESSION_NOTICE_TIME_GRACE : SESSION_NOTICE_TIME_WARNING;
        if (!queue_time_notice(c, notice)) {
            return 0;
        }
    }
    if (connection_idle_drained(&c->clock, now)) {
        return 0;
    }
    connection_busy_activity(&c->clock, &state, now);
    return 1;
}

/* Input may have changed the session. Never reuse the pre-dispatch snapshot.
 * Mark a timed-out session closing only after its last notice is queued. */
static int check_idle_time(Connection *c, const ConnectionPolicy *policy, uint64_t now) {
    ConnectionState state = runtime_connection_state(c);
    ConnectionDecision decision = connection_idle_check(policy, &c->clock, &state, now);
    if (decision == CONNECTION_CLOSE) {
        if (!queue_time_notice(c, SESSION_NOTICE_IDLE_CLOSED)) {
            return 0;
        }
        c->app.core.closing = 1;
    } else if (decision == CONNECTION_WARNING) {
        return queue_time_notice(c, SESSION_NOTICE_IDLE_WARNING);
    }
    return 1;
}

static int advance_connection(Connection *c, uint64_t now, int *timeout,
                              RuntimeSessions *sessions) {
    const ConnectionPolicy *policy = &sessions->defaults.policy;
    if (!check_session_time(c, policy, now)) {
        return 0;
    }
    RuntimeChannelStep step = runtime_channel_prepare(c, now, timeout);
    if (step == RUNTIME_CHANNEL_CLOSED) {
        return 0;
    }
    if (step != RUNTIME_CHANNEL_WAIT &&
        !advance_application(c, now, step == RUNTIME_CHANNEL_READY, &sessions->launcher)) {
        return 0;
    }
    return check_idle_time(c, policy, now);
}

/* Accepted sockets belong to the caller until the slot takes ownership.
 * Keep the raw descriptor open only if it can be attached immediately. */
static int prepare_accepted_socket(RuntimeSocket fd, const RuntimeSessions *sessions) {
    int slot = runtime_peers_first_free(sessions->peers);
    if (slot < 0 || sessions->shutdown.drain || !runtime_peers_session_available(sessions->peers) ||
        !runtime_socket_prepare_peer(fd)) {
        return -1;
    }
    return slot;
}

typedef enum { START_READY, START_REJECTED, START_LOG_FAILED } ConnectionStart;

/* The caller owns the attached socket and rolls back any partial startup. */
static ConnectionStart start_connection(Connection *c, int slot, LnSshServer *ssh,
                                        const RuntimeSessions *sessions) {
    const RuntimeSessionDefaults *defaults = &sessions->defaults;
    if (!runtime_channel_open(c, ssh, ssh_authenticate, ssh ? now_ms() : 0, defaults->terminal_mode,
                              defaults->default_encoding)) {
        return START_REJECTED;
    }

    unsigned long id = runtime_peers_take_session_id(c->owner);
    if (!id) {
        return START_REJECTED;
    }
    SessionIO io = {.context = c,
                    .write = runtime_interactive_write,
                    .online = online,
                    .drained = runtime_interactive_drained};
    (void)session_init_ui(&c->app, io, id, slot, defaults->board_enabled, defaults->member_mode,
                          defaults->menu_mode, defaults->language, sessions->ui);
    if (!c->app.core.active) {
        return START_REJECTED;
    }
    /* SSH retains its historical RAW log label. */
    const char *transport = c->terminal.mode == TERMINAL_TELNET ? "TELNET" : "RAW";
    if (!userlog_connect(slot, transport, now_ms())) {
        fprintf(stderr, "userlog: connection write failed\n");
        return START_LOG_FAILED;
    }
    c->userlog_registered = 1;
    c->clock.started = c->clock.last_input = now_ms();
    c->app.connection.zmodem_available = sessions->launcher.helper != NULL;
    c->app.connection.restore_charset = runtime_interactive_restore;
    const ConnectionShutdown *schedule = &sessions->shutdown;
    if (schedule->at) {
        unsigned remaining = connection_shutdown_remaining(schedule, now_ms());
        session_notify(&c->app, MSG_SHUTDOWN_NOTICE, remaining, schedule->reason);
    }
    vault_worker_session(slot, c->app.core.id, 1);
    return START_READY;
}

static int accept_connection(RuntimeSocket listener, LnSshServer *ssh,
                             const RuntimeSessions *sessions) {
    struct sockaddr_in peer;
    RuntimeSocket fd = runtime_socket_accept(listener, &peer);
    if (fd == RUNTIME_SOCKET_INVALID) {
        return 1;
    }
    int slot = prepare_accepted_socket(fd, sessions);
    Connection *c = runtime_peers_attach(sessions->peers, slot, fd);
    if (!c) {
        runtime_socket_close(fd);
        return 1;
    }
    runtime_socket_format_peer(&peer, c->peer, sizeof(c->peer));
    ConnectionStart result = start_connection(c, slot, ssh, sessions);
    if (result != START_READY) {
        drop(c);
    }
    /* A failed connection log write stops the server. Other rejections are local. */
    return result != START_LOG_FAILED;
}

typedef enum { WATCH_READY, WATCH_DROP, WATCH_FAILED } SessionWatch;

/* Only the cursor owner releases the slot. A journal or registration failure
 * stops preparation but leaves the already registered prefix intact. */
static SessionWatch watch_session(RuntimePoll *poll, const ConnectionCursor *cursor, uint64_t now,
                                  RuntimeSessions *sessions) {
    Connection *c = cursor->current;
    Session *s = &c->app;
    if (!userlog_update(cursor->slot, s->core.user, now) || !userlog_maintain()) {
        fprintf(stderr, "userlog: write failed\n");
        return WATCH_FAILED;
    }
    if (!advance_connection(c, now, &poll->timeout_ms, sessions)) {
        return WATCH_DROP;
    }
    /* Login or logout may have changed the recorded identity in this pass. */
    if (!userlog_update(cursor->slot, s->core.user, now)) {
        return WATCH_FAILED;
    }

    int zmodem = s->connection.zmodem;
    ConnectionPollPlan plan =
        runtime_io_poll_plan(&c->io, s->core.closing, c->ssh_input_held, zmodem);
    if (plan.drop) {
        return WATCH_DROP;
    }
    if (zmodem && !runtime_poll_wakeup(poll, zhost_control_fd(c->transfer.host))) {
        return WATCH_FAILED;
    }
    int input_ready = runtime_interactive_buffered(c);
    poll->timeout_ms =
        connection_poll_timeout(poll->timeout_ms, zmodem, input_ready, s->core.wake, now);
    if (!runtime_poll_watch(poll, c->fd, runtime_channel_interests(c, plan), cursor->slot)) {
        return WATCH_FAILED;
    }
    return WATCH_READY;
}

static int prepare_poll(RuntimePoll *poll, const RuntimeListeners *listeners,
                        RuntimeSessions *sessions) {
    if (!runtime_poll_begin(poll, listeners->plain)) {
        return 0;
    }
    if (listeners->ssh &&
        !runtime_poll_watch(poll, ln_ssh_listener(listeners->ssh), POLLIN, RUNTIME_POLL_SSH)) {
        return 0;
    }
    if (!runtime_poll_wakeup(poll, board_completion_fd())) {
        return 0;
    }
    uint64_t now = now_ms();
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(sessions->peers, &cursor)) {
        SessionWatch result = watch_session(poll, &cursor, now, sessions);
        if (result == WATCH_FAILED) {
            return 0;
        }
        if (result == WATCH_DROP) {
            drop(cursor.current);
        }
    }
    return 1;
}

/* Accept only after all existing sockets, so a new session cannot inherit
 * readiness from a previous slot owner. The plain listener retains priority. */
static int dispatch_poll(const RuntimePoll *poll, RuntimeReady *ready, LnSshServer *ssh,
                         const RuntimeSessions *sessions) {
    while (runtime_poll_next(poll, ready)) {
        Connection *c = runtime_peers_at(sessions->peers, ready->slot);
        if (!c) {
            return 0;
        }
        if (!runtime_channel_dispatch(c, ready->events)) {
            drop(c);
        }
    }
    if (ready->plain_ready && !accept_connection(ready->plain_ready->fd, NULL, sessions)) {
        return 0;
    }
    if (ssh && ready->ssh_ready) {
        return accept_connection(ready->ssh_ready->fd, ssh, sessions);
    }
    return 1;
}

/* Even on failure, service descriptors already registered for this pass. Existing
 * sockets are serviced before accepting either listener into a free slot. */
static int run_event_loop(const RuntimeListeners *listeners, RuntimeSessions *sessions) {
    const RuntimeServices services = {.peers = sessions->peers,
                                      .shutdown = &sessions->shutdown,
                                      .now_ms = now_ms,
                                      .drop = drop,
                                      .last_login = userlog_last_login};
    int result = 0;
    while (!stopping) {
        uint64_t clock = now_ms();
        ShutdownDecision shutdown = connection_shutdown_step(services.shutdown, clock);
        if (shutdown == SHUTDOWN_DRAIN) {
            runtime_services_drain(&services, clock);
        }
        if (shutdown == SHUTDOWN_STOP) {
            stopping = 1;
            break;
        }
        zhost_reap(now_ms());
        drain_board_results(&services);
        doors_reap();
        RuntimePoll events;
        if (!prepare_poll(&events, listeners, sessions)) {
            result = 1;
            stopping = 1;
        }
        RuntimeReady ready;
        RuntimePollStatus status = runtime_poll_wait(&events, &ready);
        if (status == RUNTIME_POLL_RETRY) {
            continue;
        }
        if (status == RUNTIME_POLL_FAILED) {
            return 1;
        }
        if (!dispatch_poll(&events, &ready, listeners->ssh, sessions)) {
            result = 1;
            stopping = 1;
            break;
        }
    }
    return result;
}

static int prepare_endpoint(RuntimeOptions *options, const char *program, int argc, char **argv,
                            struct sockaddr_in *addr) {
    if (options->doors_path && !door_lock_init(program)) {
        fprintf(stderr, "Door lock helper missing or unsafe\n");
        return 2;
    }
    if (!doors_config(options->doors_path)) {
        fprintf(stderr, "invalid doors configuration\n");
        return 2;
    }
    int port = runtime_parse_positionals(options, argc, argv);
    if (port < 0) {
        return 2;
    }
    if (!runtime_socket_startup()) {
        return 1;
    }
    if (!runtime_socket_endpoint(options->bind_address, (unsigned short)port, addr)) {
        fprintf(stderr, "invalid --bind address: use a numeric IPv4 address\n");
        return 2;
    }
    return 0;
}

static int start_ssh(const RuntimeOptions *options, LnSshConfig *ssh, LnSshServer **server) {
    if (ssh->port) {
        if (!options->members_file || !ssh->host_key ||
            !runtime_socket_endpoint(ssh->bind, ssh->port, NULL)) {
            fprintf(stderr, "SSH requires members, a host key and numeric IPv4 bind\n");
            return 2;
        }
        ssh->public_keys = options->ssh_keys != NULL;
        members_keys_path(options->ssh_keys);
        *server = ln_ssh_server(ssh);
        if (!*server) {
            fprintf(
                stderr,
                "SSH setup failed: check SSH-enabled build, host key permissions and listener settings\n");
            return 2;
        }
    }
    return 0;
}

/** Each setup routine publishes its handle only after a successful bind. */
static void close_listeners(const RuntimeListeners *listeners) {
    ln_ssh_server_free(listeners->ssh);
    if (listeners->plain != RUNTIME_SOCKET_INVALID) {
        runtime_socket_close(listeners->plain);
    }
}

static void stop_services(const RuntimeListeners *listeners, RuntimePeers *peers) {
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(peers, &cursor)) {
        drop(cursor.current);
    }
    runtime_peers_dispose(peers);
#ifndef _WIN32
    for (int i = 0; i < 25 && (zhost_pending() || doors_pending()); i++) {
        zhost_reap(now_ms());
        doors_reap();
        struct timespec pause = {0, 100000000};
        nanosleep(&pause, NULL);
    }
#endif
    close_listeners(listeners);
    runtime_site_close();
    (void)runtime_socket_cleanup();
}

/** Slot allocation needs the configured capacity, but must precede site text and signals. */
static int initialize_site(const RuntimeOptions *options, RuntimePeers *peers) {
    int result = runtime_site_prepare(options);
    if (result) {
        return result;
    }
    int capacity = (int)ln_limit_default("CONNECTIONS", CONNECTION_MAX, CONNECTION_DEFAULT);
    if (!runtime_peers_init(peers, capacity)) {
        fprintf(stderr, "cannot allocate connection slots\n");
        return 1;
    }
    return runtime_site_load(options, stop);
}

/** Own the slot table and both listeners through event-loop shutdown. */
static int serve(RuntimeOptions *options, LnSshConfig *ssh_config, const SessionUiConfig *ui_config,
                 struct sockaddr_in addr) {
    RuntimeListeners listeners = {.plain = RUNTIME_SOCKET_INVALID};
    RuntimePeers peers = {0};
    int result = initialize_site(options, &peers);
    if (result) {
        goto startup_failed;
    }
    result = start_ssh(options, ssh_config, &listeners.ssh);
    if (result) {
        goto startup_failed;
    }
    result = runtime_site_start_board(options);
    if (result) {
        goto startup_failed;
    }
    unsigned port;
    if (runtime_socket_listen(addr, options->bind_address, peers.capacity, &listeners.plain,
                              &port)) {
        result = 1;
        goto startup_failed;
    }
    /* All transfers share one generation sequence and the actual plain port. */
    RuntimeSessions sessions = {
        .peers = &peers,
        .defaults = options->session,
        .ui = ui_config,
        .launcher = {.helper = options->zhelper, .port = port, .next_generation = 1},
    };
    printf("LISTEN %s %u\n", options->bind_address, port);
    fflush(stdout);
    if (listeners.ssh) {
        printf("SSH LISTEN %s %u\n", ssh_config->bind, ssh_config->port);
        fflush(stdout);
    }
    result = run_event_loop(&listeners, &sessions);
    stop_services(&listeners, &peers);
    return result || record_failed;

startup_failed:
    close_listeners(&listeners);
    /* No session can hold a slot before the first event-loop pass. */
    runtime_peers_dispose(&peers);
    return result;
}

int main(int argc, char **argv) {
    const char *program = argv[0];
    SessionUiConfig ui_config = session_ui_default();
    LnSshConfig ssh_config;
    RuntimeOptions options;
    int consumed = runtime_parse_options(&options, &ssh_config, argc, argv);
    if (consumed < 0) {
        return 2;
    }
    argc -= consumed;
    argv += consumed;
    int result = runtime_configure_presentation(&options, &ui_config, program, argc);
    if (result || options.check_display) {
        return result;
    }
    struct sockaddr_in addr;
    result = prepare_endpoint(&options, program, argc, argv, &addr);
    if (result) {
        return result;
    }
    return serve(&options, &ssh_config, &ui_config, addr);
}
