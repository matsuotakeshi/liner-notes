/* Exercise an attached socket from admission through disposal. Use the real
 * slot table and descriptors, but control each external service boundary. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_lifecycle.h"
#include "runtime_channel.h"
#include "runtime_poll.h"
#include "runtime_door.h"
#include "runtime_interactive.h"
#include "runtime_records.h"
#include "vault_worker_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct LnSshServer {
    int unused;
};
struct LnSsh {
    int unused;
};

typedef enum {
    STAGE_CHANNEL_ERROR,
    STAGE_EXHAUSTED,
    STAGE_INACTIVE,
    STAGE_LOG_ERROR,
    STAGE_ACTIVE
} Stage;
static Stage stage;
static Connection *peer;
static SessionUiConfig ui;
static LnSshServer server;
static LnSsh channel;
static RuntimeSocket client;
static char events[32];
static size_t used;
static uint64_t ticks;
static int secure;
static int expected_slot;
static RuntimeRecordResult finish_result;

static void record(char event) {
    assert(peer->owner && peer->owner->occupied == 1);
    assert(used + 1 < sizeof(events));
    events[used++] = event;
    events[used] = 0;
}

static uint64_t clock_ms(void) {
    return ++ticks;
}

static int authenticate(void *context, const char *name, const char *proof, int key) {
    (void)context;
    (void)name;
    (void)proof;
    (void)key;
    assert(0 && "no authentication during setup");
    return 0;
}

int runtime_channel_open(Connection *c, LnSshServer *ssh, LnSshAuth auth, uint64_t now,
                         TerminalMode mode, TerminalEncoding encoding) {
    assert(c == peer && auth == authenticate && ssh == (secure ? &server : NULL));
    assert(now == (secure ? 1u : 0u));
    assert(mode == TERMINAL_TELNET && encoding == CHARSET_CP932);
    record('C');
    c->ssh = ssh ? &channel : NULL;
    return stage != STAGE_CHANNEL_ERROR;
}

SessionIO runtime_interactive_io(Connection *c) {
    assert(c == peer);
    record('I');
    return (SessionIO){.context = c};
}

int session_init_ui(Session *s, SessionIO io, unsigned long id, int slot, int boards, int members,
                    int menu, Language language, const SessionUiConfig *config) {
    assert(s == &peer->app && io.context == peer && id == 81 && slot == expected_slot);
    assert(boards && members && menu && language == LANGUAGE_EN && config == &ui);
    record('U');
    s->core.id = id;
    s->core.slot = slot;
    s->core.active = stage != STAGE_INACTIVE;
    /* Preserve the runtime contract: active, not the return value, decides. */
    return !s->core.active;
}

int runtime_records_start(Connection *c, uint64_t now) {
    assert(c == peer && c->app.core.slot == expected_slot && now == 1u + secure);
    record('L');
    c->userlog_registered = stage != STAGE_LOG_ERROR;
    return c->userlog_registered;
}

void runtime_interactive_restore(void *context, TerminalEncoding saved) {
    (void)context;
    (void)saved;
    assert(0 && "only register the callback");
}

unsigned connection_shutdown_remaining(const ConnectionShutdown *shutdown, uint64_t now) {
    assert(shutdown->at == 9000 && now == 3u + secure);
    record('R');
    return 7;
}

void session_notify(Session *s, MessageId id, uint32_t remaining, const char *body) {
    assert(s == &peer->app && id == MSG_SHUTDOWN_NOTICE && remaining == 7);
    assert(!strcmp(body, "maintenance"));
    record('N');
}

void vault_worker_session(int slot, unsigned long id, int active) {
    assert(slot == peer->app.core.slot && id == peer->app.core.id);
    if (active) {
        assert(slot == expected_slot && peer->userlog_registered);
        assert(peer->app.connection.restore_charset == runtime_interactive_restore);
        assert(peer->clock.started == 2u + secure && peer->clock.last_input == peer->clock.started);
    }
    record(active ? '+' : '-');
}

void runtime_door_stop(Connection *c) {
    assert(c == peer);
    record('D');
}

void runtime_transfer_stop(RuntimeTransfer *transfer) {
    assert(transfer == &peer->transfer);
    record('T');
}

static int client_eof(int timeout_ms) {
    RuntimePoll batch = {.timeout_ms = timeout_ms};
    RuntimeReady ready;
    assert(runtime_poll_watch(&batch, client, POLLIN, 0));
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    if (!runtime_poll_next(&batch, &ready)) {
        return 0;
    }
    unsigned char byte;
    return runtime_socket_read(client, &byte, 1) < 0;
}

RuntimeRecordResult runtime_records_finish(const Connection *c, uint64_t (*now_ms)(void)) {
    assert(c == peer && runtime_peers_slot(c) == expected_slot && now_ms == clock_ms);
    assert(c->userlog_registered == (stage == STAGE_ACTIVE));
    assert(c->ssh == (secure ? &channel : NULL) && !client_eof(0));
    record('F');
    return finish_result;
}

void ln_ssh_free(LnSsh *ssh) {
    assert(ssh == (secure ? &channel : NULL) && !client_eof(0));
    record('S');
}

void session_dispose(Session *s) {
    assert(s == &peer->app && !peer->ssh && client_eof(2000));
    record('A');
}

void terminal_dispose(Terminal *terminal) {
    assert(terminal == &peer->terminal);
    record('E');
}

void runtime_io_dispose(RuntimeIo *io) {
    assert(io == &peer->io);
    record('B');
}

static RuntimeSocket accept_peer(void) {
    const char *address = "127.0.0.1";
    struct sockaddr_in addr;
    RuntimeSocket listener;
    unsigned port;
    assert(runtime_socket_endpoint(address, 0, &addr));
    assert(!runtime_socket_listen(addr, address, 1, &listener, &port));
    client = socket(AF_INET, SOCK_STREAM, 0);
    assert(client != RUNTIME_SOCKET_INVALID);
    assert(runtime_socket_endpoint(address, (unsigned short)port, &addr));
    assert(!connect(client, (struct sockaddr *)&addr, sizeof(addr)));
    assert(runtime_socket_prepare_peer(client));
    RuntimePoll batch;
    RuntimeReady ready;
    assert(runtime_poll_begin(&batch, listener));
    batch.timeout_ms = 2000;
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    assert(!runtime_poll_next(&batch, &ready) && ready.plain_ready);
    RuntimeSocket fd = runtime_socket_accept(listener, &addr);
    assert(fd != RUNTIME_SOCKET_INVALID);
    runtime_socket_close(listener);
    return fd;
}

static void check_stage(Stage step, RuntimeStart outcome, int scheduled, const char *expected) {
    RuntimePeers peers = {0};
    assert(runtime_peers_init(&peers, 3));
    peers.next_session_id = step == STAGE_EXHAUSTED ? 0 : 81;
    RuntimeSessions sessions = {.peers = &peers,
                                .defaults = {.board_enabled = 1,
                                             .member_mode = 1,
                                             .menu_mode = 1,
                                             .terminal_mode = TERMINAL_TELNET,
                                             .default_encoding = CHARSET_CP932,
                                             .language = LANGUAGE_EN},
                                .ui = &ui,
                                .launcher = {.helper = scheduled ? "helper" : NULL},
                                .shutdown = {.at = scheduled ? 9000 : 0, .reason = "maintenance"}};
    used = 0;
    ticks = 0;
    stage = step;
    RuntimeSocket fd = accept_peer();
    peer = runtime_peers_attach(&peers, expected_slot, fd);
    assert(peer && peer == runtime_peers_at(&peers, expected_slot) && !client_eof(0));
    LnSshServer *ssh = secure ? &server : NULL;
    assert(runtime_connection_start(peer, ssh, &sessions, authenticate, clock_ms) == outcome);
    assert(!strcmp(events, expected) && !client_eof(0));
    assert(peer->app.connection.zmodem_available == (step == STAGE_ACTIVE && scheduled));
    unsigned long next_id = step == STAGE_CHANNEL_ERROR ? 81 : 82;
    assert(peers.next_session_id == (step == STAGE_EXHAUSTED ? 0 : next_id));
    used = 0;
    assert(runtime_connection_dispose(peer, clock_ms) == finish_result);
    assert(!strcmp(events, "FDT-SAEB"));
    assert(!peers.occupied && !peers.scan_end && !peer->owner &&
           peer->fd == RUNTIME_SOCKET_INVALID);
    used = 0;
    assert(runtime_connection_dispose(peer, clock_ms) == RUNTIME_RECORDS_OK);
    assert(!used);
    runtime_socket_close(client);
    runtime_peers_dispose(&peers);
    peer = NULL;
}

static void check_slot(void) {
    for (secure = 0; secure <= 1; secure++) {
        finish_result = RUNTIME_RECORDS_OK;
        check_stage(STAGE_CHANNEL_ERROR, RUNTIME_START_REJECTED, 1, "C");
        check_stage(STAGE_EXHAUSTED, RUNTIME_START_REJECTED, 1, "C");
        check_stage(STAGE_INACTIVE, RUNTIME_START_REJECTED, 1, "CIU");
        check_stage(STAGE_LOG_ERROR, RUNTIME_START_LOG_FAILED, 1, "CIUL");
        check_stage(STAGE_ACTIVE, RUNTIME_START_READY, 0, "CIUL+");
        check_stage(STAGE_ACTIVE, RUNTIME_START_READY, 1, "CIULRN+");
        finish_result = RUNTIME_PREFERENCES_FAILED;
        check_stage(STAGE_ACTIVE, RUNTIME_START_READY, 0, "CIUL+");
        finish_result = RUNTIME_JOURNAL_FAILED;
        check_stage(STAGE_ACTIVE, RUNTIME_START_READY, 1, "CIULRN+");
    }
}

int main(void) {
    assert(runtime_socket_startup());
    /* The first, interior and last slots must all reach the same session,
     * log and vault callbacks, even when lower slots are vacant. */
    for (expected_slot = 0; expected_slot < 3; expected_slot++) {
        check_slot();
    }
    assert(runtime_socket_cleanup());
    puts("PASS: attached session startup, rollback, service publication and socket disposal");
    return 0;
}
