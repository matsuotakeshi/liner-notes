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
#include <stdint.h>
#include <signal.h>
#include "app_limits.h"
#include "userlog_read.h"
#include "session.h"
#include "ssh_transport.h"
#include "doors.h"
#include "door_lock.h"
#include "runtime_lifecycle.h"
#include "terminal.h"
#include "zmodem_host.h"
#include "member_startup.h"
#include "runtime_socket.h"
#include "runtime_poll.h"
#include "runtime_peers.h"
#include "runtime_watch.h"
#include "runtime_records.h"
#include "runtime_services.h"
#include "runtime_queue.h"
#include "runtime_channel.h"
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

/* The attached slot owns the original socket even on a partial start.
 * SSH owns its duplicate. Keep the slot occupied until disposal is complete. */
static void drop(Connection *c) {
    if (c->fd == RUNTIME_SOCKET_INVALID) {
        return;
    }
    RuntimeRecordResult records = runtime_records_finish(c, now_ms);
    if (records != RUNTIME_RECORDS_OK) {
        record_failed = 1;
    }
    if (records == RUNTIME_JOURNAL_FAILED) {
        stopping = 1;
    }
    runtime_connection_dispose(c);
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

/* The caller still owns the descriptor on any failure. Once attached, even
 * a partial start must use the normal disconnect path. */
static Connection *attach_accepted_socket(RuntimeSocket fd, const RuntimeSessions *sessions) {
    int slot = runtime_peers_first_free(sessions->peers);
    if (slot < 0 || sessions->shutdown.drain || !runtime_peers_session_available(sessions->peers) ||
        !runtime_socket_prepare_peer(fd)) {
        return NULL;
    }
    return runtime_peers_attach(sessions->peers, slot, fd);
}

static int accept_connection(RuntimeSocket listener, LnSshServer *ssh,
                             const RuntimeSessions *sessions) {
    struct sockaddr_in peer;
    RuntimeSocket fd = runtime_socket_accept(listener, &peer);
    if (fd == RUNTIME_SOCKET_INVALID) {
        return 1;
    }
    Connection *c = attach_accepted_socket(fd, sessions);
    if (!c) {
        runtime_socket_close(fd);
        return 1;
    }
    runtime_socket_format_peer(&peer, c->peer, sizeof(c->peer));
    RuntimeStart result = runtime_connection_start(c, ssh, sessions, ssh_authenticate, now_ms);
    if (result != RUNTIME_START_READY) {
        drop(c);
    }
    /* A failed connection log write stops the server. Other rejections are local. */
    return result != RUNTIME_START_LOG_FAILED;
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
    if (!runtime_queue_watch(poll)) {
        return 0;
    }
    uint64_t now = now_ms();
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(sessions->peers, &cursor)) {
        RuntimeWatch result = runtime_watch_session(poll, &cursor, now, &sessions->defaults.policy,
                                                    &sessions->launcher);
        if (result == RUNTIME_WATCH_FAILED) {
            return 0;
        }
        if (result == RUNTIME_WATCH_DROP) {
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

/* A partial batch gets one final wait. Dispatch its ready prefix before
 * reporting failure, but never retry a failed preparation. The cursor
 * borrows entries from this batch only until dispatch completes. */
static int poll_connections(const RuntimeListeners *listeners, RuntimeSessions *sessions) {
    RuntimePoll events;
    int prepared = prepare_poll(&events, listeners, sessions);
    RuntimeReady ready;
    RuntimePollStatus status = runtime_poll_wait(&events, &ready);
    if (status == RUNTIME_POLL_RETRY) {
        return prepared;
    }
    if (status == RUNTIME_POLL_FAILED) {
        return 0;
    }
    if (!dispatch_poll(&events, &ready, listeners->ssh, sessions)) {
        return 0;
    }
    return prepared;
}

static int run_event_loop(const RuntimeListeners *listeners, RuntimeSessions *sessions) {
    const RuntimeServices services = {.peers = sessions->peers,
                                      .shutdown = &sessions->shutdown,
                                      .now_ms = now_ms,
                                      .drop = drop,
                                      .last_login = userlog_last_login};
    while (!stopping) {
        uint64_t clock = now_ms();
        ShutdownDecision shutdown = connection_shutdown_step(services.shutdown, clock);
        if (shutdown == SHUTDOWN_DRAIN) {
            runtime_services_drain(&services, clock);
        }
        if (shutdown == SHUTDOWN_STOP) {
            break;
        }
        zhost_reap(now_ms());
        runtime_queue_drain(&services);
        doors_reap();
        if (!poll_connections(listeners, sessions)) {
            return 1;
        }
    }
    return 0;
}

static int configure_doors(const char *path, const char *program) {
    if (path && !door_lock_init(program)) {
        fprintf(stderr, "Door lock helper missing or unsafe\n");
        return 0;
    }
    if (!doors_config(path)) {
        fprintf(stderr, "invalid doors configuration\n");
        return 0;
    }
    return 1;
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
    if (!configure_doors(options.doors_path, program)) {
        return 2;
    }
    int port = runtime_parse_positionals(&options, argc, argv);
    if (port < 0) {
        return 2;
    }

    /* Start socket I/O before parsing the bind address, as on the SSH path.
     * Balance every successful startup after releasing any acquired sockets. */
    if (!runtime_socket_startup()) {
        return 1;
    }
    struct sockaddr_in addr;
    if (runtime_socket_endpoint(options.bind_address, (unsigned short)port, &addr)) {
        result = serve(&options, &ssh_config, &ui_config, addr);
    } else {
        fprintf(stderr, "invalid --bind address: use a numeric IPv4 address\n");
        result = 2;
    }
    (void)runtime_socket_cleanup();
    return result;
}
