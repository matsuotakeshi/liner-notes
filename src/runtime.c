/* Liner notes: a native C BBS inspired by RTBBS. No legacy ASM/ABI emulation. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_limits.h"
#include "decimal_input.h"
#include "connection_core.h"
#include "connection_protocol.h"
#include "storage_sqlite.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include "board.h"
#include "app_limits.h"
#include "activity.h"
#include "userlog.h"
#include "vault.h"
#include "ui.h"
#include "session.h"
#include "session_display.h"
#include "session_io.h"
#include "ssh_transport.h"
#include "doors.h"
#include "door_protocol.h"
#include "door_diagnostics.h"
#include "door_lock.h"
#include "store_limits.h"
#include "chat.h"
#include "menu.h"
#include "vault_bridge.h"
#include "vault_worker.h"
#include "terminal.h"
#include "zmodem_host.h"
#include "members.h"
#include <limits.h>
#include <openssl/crypto.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET socket_t;
typedef WSAPOLLFD pollfd_t;
#define INVALID INVALID_SOCKET
#define close_socket closesocket
#define poll_sockets WSAPoll
static int retryable(void) {
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
}
static int nonblock(socket_t s) {
    u_long one = 1;
    return ioctlsocket(s, FIONBIO, &one);
}
static uint64_t now_ms(void) {
    return GetTickCount64();
}
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <time.h>
typedef int socket_t;
typedef struct pollfd pollfd_t;
#define INVALID (-1)
#define close_socket close
#define poll_sockets poll
static int retryable(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
static int nonblock(socket_t s) {
    int flags = fcntl(s, F_GETFL);
    if (flags < 0 || fcntl(s, F_SETFD, FD_CLOEXEC) < 0)
        return -1;
    return fcntl(s, F_SETFL, flags | O_NONBLOCK);
}
static uint64_t now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
#endif

static int listener_error(socket_t listener, const char *operation, const char *address,
                          unsigned port) {
#ifdef _WIN32
    int error = WSAGetLastError();
    fprintf(stderr, "listen setup failed: %s %s:%u: Winsock error %d\n", operation, address, port,
            error);
#else
    int error = errno;
    fprintf(stderr, "listen setup failed: %s %s:%u: %s (errno=%d)\n", operation, address, port,
            strerror(error), error);
#endif
    if (listener != INVALID)
        close_socket(listener);
    return 1;
}

#define SLOTS slot_capacity
#define CAP (INPUT_LINE_MAX + 4096)
#define OUT_CAP (CONTENT_DISPLAY * 2)
#include <stddef.h>
typedef struct {
    socket_t fd;
    char peer[64];
    uint64_t rx_bytes, tx_bytes;
    int userlog_registered;
    ConnectionClock clock;
    LnSsh *ssh;
    int ssh_input_held, charset_explicit;
    Session app;
    Terminal terminal;
    unsigned char input[CAP], output[OUT_CAP];
    size_t used;
    ConnectionOutput pending;
    SessionTransferOwner zowner;
    Door *door;
    ZHost *zhost;
    int zgeneration;
    int zresult;
    ZHostReceipt zreceipt;
    ConnectionTransferDrain zdrain;
} Connection;
static int slot_capacity;
static Connection *connections;
static unsigned long next_id = 1;
static const char *zhelper;
static unsigned service_port;
static int next_zgeneration = 1;
static SessionAccountEpochs account_epochs;
static int board_enabled, member_mode, menu_mode;
static TerminalMode terminal_mode = TERMINAL_RAW;
static Language default_language = LANGUAGE_JA;
static TerminalEncoding default_encoding = CHARSET_UTF8;
static ConnectionShutdown shutdown_state;
static volatile sig_atomic_t stopping;
static int log_failed;
static ConnectionPolicy policy = {.idle_seconds = 600, .warning_seconds = 60, .grace_seconds = 30};
static void stop(int sig) {
    (void)sig;
    stopping = 1;
}
static void stop_transfer_helper(Connection *c) {
    zhost_stop(c->zhost);
    c->zhost = NULL;
}

static void stop_door(Connection *c) {
    door_stop(c->door);
    c->door = NULL;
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

/* The final account change must precede the end record. A failed update
 * leaves the journal for recovery rather than appending a misleading end. */
static int finish_userlog(const Connection *c) {
    if (c->fd == INVALID || !c->userlog_registered) {
        return 1;
    }
    int slot = c->app.core.slot;
    return userlog_update(slot, c->app.core.user, now_ms()) && userlog_disconnect(slot, now_ms());
}

/* Only the received prefix may contain data. Keep the next command intact
 * and erase the vacated tail, including duplicate bytes after a move. */
static void consume_input(Connection *c, size_t consumed) {
    if (!consumed) {
        return;
    }
    c->used -= consumed;
    if (c->used) {
        memmove(c->input, c->input + consumed, c->used);
    }
    OPENSSL_cleanse(c->input + c->used, consumed);
}

/* Both sides of a Door transition and an interrupted scan drop queued
 * keystrokes as well as partial text. Leave protocol negotiation intact. */
static void discard_typeahead(Connection *c) {
    consume_input(c, c->used);
    terminal_clear(&c->terminal);
}

/* Include previously sent bytes and any stale tail left by compaction. */
static void discard_output(Connection *c) {
    OPENSSL_cleanse(c->output, c->pending.highwater);
    c->pending = (ConnectionOutput){0};
}

static void drop(Connection *c) {
    if (c->fd == INVALID) {
        return; /* Unused slots contain no live secrets/resources. */
    }
    if (c->app.core.id) {
        board_conference_session(c->app.core.slot, 0, 0, 0);
    }
    if (!save_disconnect_preferences(&c->app)) {
        log_failed = 1;
    }
    if (!finish_userlog(c)) {
        fprintf(stderr, "userlog: disconnect write failed\n");
        log_failed = 1;
        stopping = 1;
    }
    stop_door(c);
    stop_transfer_helper(c);
    vault_worker_session(c->app.core.slot, c->app.core.id, 0);
    ln_ssh_free(c->ssh);
    c->ssh = NULL;
    if (c->fd != INVALID)
        close_socket(c->fd);
    session_dispose(&c->app);
    terminal_dispose(&c->terminal);
    /* Only output bytes ever written can contain data. Avoid touching several
     * MiB of unused BSS for each idle connection while shutting down. */
    OPENSSL_cleanse(c->input, sizeof(c->input));
    discard_output(c);
    OPENSSL_cleanse(c, offsetof(Connection, app));
    OPENSSL_cleanse((char *)c + offsetof(Connection, used),
                    sizeof(*c) - offsetof(Connection, used));
    c->fd = INVALID;
}
static ConnectionState connection_state(Connection *c) {
    Session *s = &c->app;
    SessionUiSnapshot ui = session_ui_snapshot(s);
    return (ConnectionState){.user = s->core.user,
                             .level = s->core.member_level,
                             .admin = s->core.admin,
                             .closing = s->core.closing,
                             .door = s->connection.door,
                             .zmodem = s->connection.zmodem,
                             .binary = s->connection.binary,
                             .pending = s->core.pending,
                             .secret = ui.secret || (c->ssh && !ln_ssh_ready(c->ssh)),
                             .menu = ui.menu,
                             .chat = ui.chatting,
                             .editing = ui.editing};
}
static int output_ready(const Connection *c) {
    return connection_output_ready(c->pending.queued, sizeof(c->output));
}

static int app_drained(void *context) {
    return ((Connection *)context)->pending.queued == 0;
}
static int queue_bytes(void *context, const unsigned char *data, size_t size) {
    Connection *c = context;
    return connection_output_append(&c->pending, c->output, sizeof(c->output), data, size);
}
static int interactive_transport(const Connection *c) {
    return c->terminal.mode != TERMINAL_RAW && !session_uses_connector(&c->app);
}

static int interactive_text(const Connection *c) {
    return interactive_transport(c) && session_ui_snapshot(&c->app).menu;
}

static int app_write(void *context, const char *data, size_t size) {
    Connection *c = context;
    Terminal *t = &c->terminal;
    terminal_set_binary(t, c->app.connection.binary || c->app.connection.zmodem ||
                               c->app.connection.door);
    /* The sink only queues bytes. One UI snapshot covers this write and
     * any redraw, but must not survive a return to the session. */
    int interactive = interactive_transport(c);
    SessionUiSnapshot ui = {0};
    if (interactive || (t->mode != TERMINAL_RAW && t->size)) {
        ui = session_ui_snapshot(&c->app);
    }
    terminal_set_text_encoding(t, interactive && ui.menu);
    if (!terminal_write_text(t, (const unsigned char *)data, size)) {
        return 0;
    }
    /* Encoding changes can clear the line. Recheck its size after the write. */
    if (ui.redraw && t->size && t->mode != TERMINAL_RAW) {
        return terminal_write_text(t, (const unsigned char *)t->line, t->size);
    }
    return 1;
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
    int accepted = session_submit(&c->app, q) == SESSION_OPERATION_ACCEPTED;
    OPENSSL_cleanse(q, sizeof(*q));
    free(q);
    return accepted;
}
typedef struct {
    int next;
    int slot; /* Physical slot, valid together with current after a successful advance. */
    Connection *current;
} ConnectionCursor;

/* Check each slot at visit time. Closing and unauthenticated sessions count
 * until their socket is dropped. Start each pass with a zeroed local cursor
 * so nested queries cannot affect an ongoing broadcast. */
static int advance_cursor(ConnectionCursor *cursor) {
    while (cursor->next < SLOTS) {
        int slot = cursor->next++;
        Connection *c = &connections[slot];
        if (c->fd != INVALID) {
            cursor->slot = slot;
            cursor->current = c;
            return 1;
        }
    }
    cursor->current = NULL;
    return 0;
}

static unsigned online(void *context) {
    (void)context;
    unsigned count = 0;
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        count++;
    }
    return count;
}

static void notify_all(MessageId id, uint32_t number, const char *body) {
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        session_notify(&cursor.current->app, id, number, body);
    }
}

/* Slot lookup only. A reused slot does not establish ownership of a reply.
 * Session Core checks ordinary completions and password changes. Door and
 * transfer completions also require the original transport to be live. */
static Connection *completion_slot(const BoardResult *r) {
    if (r->slot < 0 || r->slot >= SLOTS) {
        return NULL;
    }
    return &connections[r->slot];
}

static int live_transport_matches(const Connection *c, const BoardResult *r) {
    return c->fd != INVALID && c->app.core.id == r->session;
}

/* The typed page and RAW reply must describe the same filtered catalog. */
static void door_list_result(BoardResult *r) {
    DoorListing listing = {0};
    doors_listing(r->service_next, &listing);
    if (r->structured) {
        OPERATION_PAGE(r, DOORS, doors, listing);
    }
    door_protocol_list(&listing, r->text, sizeof(r->text));
}

static void reject_door_launch(BoardResult *r, DoorRequestError error) {
    r->feedback.door_error = error;
    r->feedback.failed = 1;
    strcpy(r->text, door_protocol_launch_error(error));
}

static void door_result(BoardResult *r) {
    if (!r->service_number) {
        door_list_result(r);
        return;
    }
    Connection *c = completion_slot(r);
    if (!c) {
        return;
    }
    Session *s = &c->app;
    if (!live_transport_matches(c, r) || !s->core.user || s->core.closing ||
        !s->connection.binary_allowed || c->door) {
        door_launch_diagnostic("session-admission", 0);
        reject_door_launch(r, DOOR_REQUEST_DENIED);
        return;
    }
    int terminal_select =
        c->terminal.mode == TERMINAL_TELNET && !c->ssh && !session_uses_connector(s);
    c->door = door_start(r->service_number, r->service_next, s->core.user, s->core.username,
                         s->connection.columns, s->connection.rows, now_ms(), s->core.id,
                         s->core.user_epoch, terminal_select, &r->feedback.door_error);
    if (!c->door) {
        reject_door_launch(r, r->feedback.door_error);
        return;
    }
    s->connection.door = 1;
    discard_typeahead(c);
    session_scan_pause(s);
    if (!session_notice(s, SESSION_NOTICE_DOOR, 0, 0, 0, r->text, sizeof(r->text))) {
        session_abort(s);
    }
}

/** Publish an authorized snapshot only on success. Statistics never carry a cursor. */
static const char *userlog_page(BoardResult *r, int all, uint64_t now) {
    uint32_t next;
    if (r->service_action == 'u') {
        UserlogSessionPage page;
        const char *error =
            userlog_session_page(r->service_number, r->service_next, all, now, &page);
        if (error) {
            return error;
        }
        OPERATION_PAGE(r, USERTABLE, usertable, page);
        next = page.next;
    } else {
        int stats = r->service_action == 'V';
        UserlogReport page;
        const char *error =
            userlog_snapshot(r->service_number, r->service_next, all, stats, now, &page);
        if (error) {
            return error;
        }
        if (stats) {
            OPERATION_PAGE(r, USERSTATS, userlog, page);
            return NULL;
        }
        OPERATION_PAGE(r, USERLOG, userlog, page);
        next = page.next;
    }
    r->feedback.page_found = 1;
    r->feedback.page_next = next;
    return NULL;
}

/** Keep the RAW report and error text separate from structured page feedback. */
static void userlog_result(BoardResult *r) {
    int all = !strcmp(r->service_text, "ALL");
    uint64_t now = now_ms();
    if (r->structured) {
        const char *error = userlog_page(r, all, now);
        if (error) {
            r->feedback.failed = 1;
            snprintf(r->text, sizeof(r->text), "%s", error);
        }
    } else if (r->service_action == 'u') {
        userlog_table(r->service_number, r->service_next, all, now, r->text, sizeof(r->text));
    } else {
        userlog_report(r->service_number, r->service_next, all, r->service_action == 'V', now,
                       r->text, sizeof(r->text));
    }
}

static void summarize_connection(Connection *c, ConnectionSummary *row) {
    ConnectionState state = connection_state(c);
    memset(row, 0, sizeof(*row));
    row->id = c->app.core.id;
    row->mode = connection_mode(&state);
    row->telnet = c->ssh ? 2 : c->terminal.mode == TERMINAL_TELNET;
    snprintf(row->login, sizeof(row->login), "%s",
             c->app.core.user ? c->app.core.username : "guest");
    snprintf(row->peer, sizeof(row->peer), "%s", c->peer);
    row->elapsed = connection_elapsed(now_ms(), c->clock.started) / 1000;
    row->idle = connection_elapsed(now_ms(), c->clock.last_input) / 1000;
    row->rx = c->rx_bytes;
    row->tx = c->tx_bytes;
    row->queued = c->pending.queued;
    row->columns = c->app.connection.columns;
    row->rows = c->app.connection.rows;
}

/** Build the owned page in place. RAW needs just the current row, and must
 * not modify the result page even when the report exceeds the text buffer. */
static void connection_list_result(BoardResult *r) {
    ConnectionCursor cursor = {0};
    if (r->structured) {
        size_t count = 0;
        while (advance_cursor(&cursor)) {
            summarize_connection(cursor.current, &r->page.data.connections.rows[count]);
            count++;
        }
        r->page.kind = OPERATION_PAGE_CONNECTIONS;
        r->page.data.connections.count = count;
        return;
    }
    ConnectionReport report = connection_protocol_begin(r->text, sizeof(r->text));
    while (advance_cursor(&cursor)) {
        ConnectionSummary row;
        summarize_connection(cursor.current, &row);
        connection_protocol_append(&report, &row);
    }
    if (!connection_protocol_finish(&report)) {
        r->feedback.failed = 1;
        strcpy(r->text, "ERR connection report\r\n");
    }
}

static int disconnect_target(uint32_t id) {
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        Connection *c = cursor.current;
        if (c->app.core.id == id) {
            drop(c);
            return 1;
        }
    }
    return 0;
}

static void control_result(BoardResult *r) {
    ConnectionReply reply;
    switch (r->service_action) {
    case 'A':
        notify_all(MSG_ADMIN_NOTICE, 0, r->service_text);
        reply = CONNECTION_ANNOUNCED;
        break;
    case 'K':
        r->feedback.failed = !disconnect_target(r->service_number);
        reply = r->feedback.failed ? CONNECTION_MISSING : CONNECTION_DISCONNECTED;
        break;
    case 'C':
        connection_shutdown_cancel(&shutdown_state);
        notify_all(MSG_SHUTDOWN_CANCELLED, 0, "");
        reply = CONNECTION_CANCELLED;
        break;
    case 'S':
        connection_shutdown_schedule(&shutdown_state, now_ms(), r->service_number, r->service_text);
        notify_all(MSG_SHUTDOWN_NOTICE, r->service_number, shutdown_state.reason);
        reply = CONNECTION_SCHEDULED;
        break;
    default:
        return;
    }
    if (!connection_protocol_reply(reply, r->service_number, r->text, sizeof(r->text))) {
        r->feedback.failed = 1;
    }
    if (!r->feedback.failed && reply != CONNECTION_ANNOUNCED) {
        r->feedback.connection_control = 1;
    }
}

/* Account-wide changes spare the initiating connection, not every login
 * of the same member. Access and board updates have no such exception. */
static void revoke_other_sessions(unsigned long initiator) {
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        Session *s = &cursor.current->app;
        if (s->core.id != initiator) {
            session_revoke(s);
        }
    }
}

/* Finish one kind of refresh before starting the next. Callbacks may change
 * the set of live slots, so each pass must start with a fresh cursor. */
static void refresh_sessions(void (*refresh)(Session *)) {
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        refresh(&cursor.current->app);
    }
}

static void service_result(BoardResult *r) {
    if (r->service_action == 'J') {
        door_result(r);
        return;
    }
    if (r->all_accounts_changed) {
        revoke_other_sessions(r->session);
    }
    if (r->access_refresh) {
        refresh_sessions(session_access_refresh);
    }
    /* A history reply takes precedence over a simultaneous board refresh. */
    if (r->service_action == 'u' || r->service_action == 'U' || r->service_action == 'V') {
        userlog_result(r);
    } else if (r->service_action == 'b' || r->board_refresh) {
        refresh_sessions(session_board_refresh);
    } else if (r->service_action == 'L') {
        connection_list_result(r);
    } else if (r->service_action && !strchr("GgM", r->service_action)) {
        control_result(r);
    }
}

static int zbytes(void *context, const unsigned char *bytes, size_t size) {
    Connection *c = context;
    return terminal_write(&c->terminal, bytes, size);
}
/* Snapshot before helper teardown, even on failed startup. A successful
 * personal receive still needs to be accepted once the terminal is quiet. */
static void begin_transfer_drain(Connection *c, int done, uint64_t now) {
    c->zreceipt = zhost_receipt(c->zhost);
    c->zresult = done > 0;
    connection_transfer_end(&c->zdrain, now);
}

/* Discard trailing wire bytes before returning control to the terminal. */
static int zfinish_pending(Connection *c, uint64_t now) {
    int discarded = c->used != 0;
    if (discarded) {
        consume_input(c, c->used);
    }
    TransferDrainDecision decision = connection_transfer_step(&c->zdrain, now, discarded);
    if (decision == TRANSFER_DRAIN_DROP) {
        return 0;
    }
    if (decision == TRANSFER_DRAIN_WAIT) {
        return 1;
    }
    Session *s = &c->app;
    terminal_set_binary(&c->terminal, 0);
    if (c->zhost) {
        size_t size;
        const char *payload = zhost_personal_payload(c->zhost, &size);
        c->zresult = payload && session_personal_received(s, c->zowner, payload, size);
        stop_transfer_helper(c);
    }
    session_zmodem_finish(s, c->zresult, c->zreceipt.id, c->zreceipt.size, c->zreceipt.recovery);
    return 1;
}

/* A failed helper launch starts a drain, not a transport failure. Only
 * Z_READY allows the caller to continue using the helper in this pass. */
typedef enum { Z_READY, Z_DRAINING, Z_DISCONNECT } ZStep;

static ZStep zstart_transfer(Connection *c, uint64_t now) {
    Session *s = &c->app;
    if (next_zgeneration == INT_MAX) {
        return Z_DISCONNECT;
    }
    c->zgeneration = next_zgeneration++;
    c->zowner = session_transfer_owner(s);
    unsigned ident = s->connection.zmodem_id;
    const char *argument = s->connection.zmodem_text;
    char personal[64];
    if (zhost_personal_transfer(s->connection.zmodem_receive)) {
        ident = (unsigned)c->zgeneration;
        snprintf(personal, sizeof(personal), "%lu:%.5s", c->zowner.session, argument);
        argument = personal;
    }
    c->zhost = zhost_start(zhelper, s->connection.zmodem_receive, ident, s->core.username, argument,
                           service_port, now, s->connection.zmodem_protocol);
    if (c->zhost && s->connection.zmodem_receive == ZHOST_SEND_BINARY) {
        size_t size;
        const char *data = session_personal_source(s, c->zowner, &size);
        if (!zhost_personal_source(c->zhost, data, size)) {
            stop_transfer_helper(c);
        }
    }
    if (!c->zhost) {
        begin_transfer_drain(c, -1, now);
        return Z_DRAINING;
    }
    return Z_READY;
}

/* Progress is available only once the helper has drained the wire. Queue it
 * before recording completion, even if this is the final pump. */
static int queue_transfer_progress(Connection *c) {
    uint64_t bytes, total;
    if (!zhost_progress(c->zhost, &bytes, &total)) {
        return 1;
    }
    char text[192];
    unsigned percent = total ? (unsigned)(bytes * 100 / total) : 100;
    return session_notice(&c->app, SESSION_NOTICE_PROGRESS, percent, bytes, total, text,
                          sizeof(text)) &&
           zbytes(c, (const unsigned char *)text, strlen(text));
}

/* A completed personal receive keeps its helper until the quiet interval ends. */
static ZStep zpump_transfer(Connection *c, uint64_t now) {
    Session *s = &c->app;
    int done = zhost_pump(c->zhost, zbytes, c, now);
    if (!queue_transfer_progress(c)) {
        return Z_DISCONNECT;
    }
    if (done) {
        begin_transfer_drain(c, done, now);
        if (done < 0 || !zhost_personal_receive(s->connection.zmodem_receive)) {
            stop_transfer_helper(c);
        }
        consume_input(c, c->used);
        return Z_DRAINING;
    }
    return Z_READY;
}

static int zroute_request(Connection *c, const char *line) {
    BoardRequest q;
    if (!session_transfer_helper_request(&c->app, c->zgeneration, line, &q)) {
        return 0;
    }
    /* A busy worker leaves this request pending without blocking wire input. */
    if (board_submit(&q)) {
        zhost_submitted(c->zhost);
    }
    return 1;
}

typedef enum { STREAM_TRANSFER, STREAM_DOOR } StreamDestination;
typedef enum { STREAM_CONTINUE, STREAM_RETURN_TO_BBS, STREAM_DISCONNECT } StreamResult;

static int prepare_stream(Connection *c) {
    if (!c->app.core.active || c->app.core.closing) {
        return 0;
    }
    terminal_set_binary(&c->terminal, 1);
    return 1;
}

/* Check room before consuming even a Telnet control byte. On disconnect,
 * drop owns the entire buffer. Only a Door interprets decoded Ctrl-]. */
static StreamResult forward_stream_input(Connection *c, StreamDestination destination, uint64_t now,
                                         int allow_input) {
    size_t consumed = 0;
    const int to_door = destination == STREAM_DOOR;
    StreamResult result = STREAM_CONTINUE;
    while (allow_input && consumed < c->used) {
        int room = to_door ? door_room(c->door) : zhost_room(c->zhost);
        if (!room) {
            break;
        }
        unsigned char byte;
        int decoded = terminal_binary_receive(&c->terminal, c->input[consumed++], &byte);
        if (decoded < 0) {
            return STREAM_DISCONNECT;
        }
        if (!decoded) {
            continue;
        }
        if (!to_door) {
            if (!zhost_input(c->zhost, byte)) {
                return STREAM_DISCONNECT;
            }
            continue;
        }
        connection_input(&c->clock, now);
        if (byte == 29 || !door_input(c->door, byte)) {
            result = STREAM_RETURN_TO_BBS;
            break;
        }
    }
    consume_input(c, consumed);
    return result;
}

static int zadvance(Connection *c, uint64_t now, int allow_input) {
    /* The helper and zhost watchdog enforce inactivity, not total receive time. */
    if (!prepare_stream(c) || !terminal_binary_ready(&c->terminal)) {
        return 0;
    }
    if (c->zdrain.finished) {
        return zfinish_pending(c, now);
    }
    ZStep step = c->zhost ? Z_READY : zstart_transfer(c, now);
    if (step == Z_READY && output_ready(c)) {
        step = zpump_transfer(c, now);
    }
    if (step != Z_READY) {
        return step == Z_DRAINING;
    }
    const char *line = zhost_request(c->zhost);
    if (line && !zroute_request(c, line)) {
        return 0;
    }
    return forward_stream_input(c, STREAM_TRANSFER, now, allow_input) != STREAM_DISCONNECT;
}

/* Use the session's normalized dimensions for both transports. A vanished
 * PTY is handled by door_pump and must not end the BBS connection. */
static void apply_dimensions(Session *s, Door *door, unsigned columns, unsigned rows) {
    session_dimensions(s, columns, rows);
    if (door) {
        (void)door_resize(door, s->connection.columns, s->connection.rows);
    }
}

/* Compare the raw reports first: no NAWS means keep the member's settings. */
static void apply_naws(Connection *c, Door *door, unsigned old_width, unsigned old_height) {
    const Terminal *t = &c->terminal;
    if (t->mode == TERMINAL_TELNET &&
        (old_width != t->telnet.width || old_height != t->telnet.height)) {
        apply_dimensions(&c->app, door, t->telnet.width, t->telnet.height);
    }
}

static int door_advance(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    if (!prepare_stream(c)) {
        return 0;
    }
    unsigned old_width = c->terminal.telnet.width, old_height = c->terminal.telnet.height;
    StreamResult result = forward_stream_input(c, STREAM_DOOR, now, allow_input);
    if (result == STREAM_DISCONNECT) {
        return 0;
    }
    int done = result == STREAM_RETURN_TO_BBS;
    apply_naws(c, done ? NULL : c->door, old_width, old_height);
    if (!done && output_ready(c)) {
        done = door_pump(c->door, zbytes, c, now);
    }
    if (done) {
        stop_door(c);
        s->connection.door = 0;
        discard_typeahead(c);
        terminal_set_binary(&c->terminal, 0);
        session_door_finish(s);
    }
    return 1;
}

static void charset_notice(Connection *c, DisplayScreen screen, TerminalEncoding encoding) {
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_charset_notice(&c->app, screen, terminal_encoding_name(encoding),
                                              text, sizeof(text)))
        session_impl_queue_text(&c->app, text);
    else
        session_display_unavailable(&c->app);
}
static void restore_charset(void *context, TerminalEncoding saved) {
    Connection *c = context;
    if (c->charset_explicit || c->terminal.mode == TERMINAL_RAW)
        return;
    int interactive = interactive_text(c);
    TerminalEncoding encoding = interactive && saved != CHARSET_UNSET ? saved : default_encoding;
    if (encoding == c->terminal.charset.encoding)
        return;
    int restored = terminal_charset_set(&c->terminal.charset, encoding);
    if (interactive)
        charset_notice(
            c, restored ? DISPLAY_GUIDE_CHARSET_RESTORED : DISPLAY_GUIDE_CHARSET_RESTORE_FAILED,
            encoding);
}
/* Match an uppercase ASCII display command in menu mode only. An empty
 * borrowed suffix asks for the current setting. Only spaces separate values. */
static const char *display_argument(const Connection *c, const char *key) {
    const char *line = c->terminal.line;
    size_t len = strlen(key);
    if (c->terminal.size < len || (line[len] && line[len] != ' ') || !interactive_text(c)) {
        return NULL;
    }
    for (size_t i = 0; i < len; i++) {
        if (line[i] != key[i] && line[i] != key[i] - 'A' + 'a') {
            return NULL;
        }
    }
    const char *value = line + len;
    while (*value == ' ') {
        value++;
    }
    return value;
}

static int appearance_command(Connection *c) {
    const char *value = display_argument(c, "THEME");
    if (!value) {
        return 0;
    }
    if (!session_display_theme_command(&c->app, value))
        return 0;
    if (!c->app.core.pending)
        session_impl_prompt(&c->app);
    return 1;
}

/* A successful selection, even of the active codec, overrides login restore.
 * A rejected name or unavailable converter must preserve the previous choice. */
static DisplayScreen select_charset(Connection *c, const char *value, DisplayMenuView *menu) {
    TerminalEncoding encoding;
    if (!terminal_encoding_parse(value, &encoding) ||
        !terminal_charset_set(&c->terminal.charset, encoding)) {
        return DISPLAY_GUIDE_CHARSET_INVALID;
    }
    c->charset_explicit = 1;
    menu->charset_name = terminal_encoding_name(encoding);
    return DISPLAY_GUIDE_CHARSET_SELECTED;
}

static void list_charsets(Session *s, const char *current) {
    char available[128] = "";
    if (!terminal_charset_list(available, sizeof(available))) {
        session_display_unavailable(s);
        return;
    }
    DisplayMenuView menu = {.charset_name = current, .charset_list = available};
    session_display_menu_or_notice(s, DISPLAY_CHARSET_LIST, &menu);
}

static int encoding_command(Connection *c) {
    const char *value = display_argument(c, "CHARSET");
    Session *s = &c->app;
    if (!value || !session_ui_command_ready(s)) {
        return 0;
    }
    DisplayMenuView menu = {.charset_name = terminal_encoding_name(c->terminal.charset.encoding)};
    DisplaySettingAction action = session_display_action(value);
    if (action == SETTING_LIST) {
        list_charsets(s, menu.charset_name);
    } else if (action == SETTING_SAVE || action == SETTING_RESET) {
        TerminalEncoding target =
            action == SETTING_RESET ? CHARSET_UNSET : c->terminal.charset.encoding;
        if (session_display_charset_save(s, target, &menu)) {
            return 1; /* The queued result owns the prompt. */
        }
    } else {
        DisplayScreen screen = *value ? select_charset(c, value, &menu) : DISPLAY_CHARSET_HELP;
        session_display_menu_or_notice(s, screen, &menu);
    }
    session_impl_prompt(s);
    return 1;
}

static int handle_scan_input(Connection *c, uint64_t now) {
    int stop = terminal_receive_interrupt(&c->terminal, c->input, c->used);
    if (stop < 0) {
        return 0;
    }
    if (stop) {
        connection_input(&c->clock, now);
        discard_typeahead(c);
        session_scan_stop(&c->app);
    } else {
        consume_input(c, c->used);
    }
    return 1;
}

typedef enum { INPUT_CONTINUE, INPUT_COMPLETE, INPUT_DISCONNECT } InputStep;

static InputStep receive_frame_byte(Connection *c, unsigned char input, uint64_t now) {
    Session *s = &c->app;
    unsigned char byte;
    int decoded = terminal_binary_receive(&c->terminal, input, &byte);
    if (decoded < 0) {
        return INPUT_DISCONNECT;
    }
    int complete = decoded ? session_binary_byte(s, byte, now) : 0;
    if (!s->core.active || complete < 0) {
        return INPUT_DISCONNECT;
    }
    return complete ? INPUT_COMPLETE : INPUT_CONTINUE;
}

static int secret_echo_refused(const Terminal *t, int secret) {
    return secret && t->mode == TERMINAL_TELNET && !telnet_echo(&t->telnet);
}

/* Apply a completed terminal event under the current prompt, then check the
 * next prompt's echo policy before decoding any remaining bytes. */
static void dispatch_terminal_event(Connection *c, int result, uint64_t now) {
    Session *s = &c->app;
    Terminal *t = &c->terminal;
    s->connection.binary_allowed = terminal_binary_ready(t);
    if (result == TERMINAL_KEY) {
        session_key(s, t->key, now);
    } else if (result == TERMINAL_ENCODING_ERROR) {
        charset_notice(c, DISPLAY_GUIDE_CHARSET_RETRY, t->charset.encoding);
        if (s->core.active) {
            session_impl_prompt(s);
        }
    } else if (!appearance_command(c) && !encoding_command(c)) {
        session_line(s, t->line, t->size, now);
    }
    terminal_clear(t);
    /* A completed command may have just switched to secret input. */
    if (secret_echo_refused(t, session_secret(s))) {
        session_abort(s);
    }
}

static InputStep receive_text_byte(Connection *c, unsigned char input, uint64_t now) {
    Session *s = &c->app;
    Terminal *t = &c->terminal;
    unsigned old_width = t->telnet.width, old_height = t->telnet.height;
    size_t old_size = t->size;
    /* The decoder can change Telnet echo and dimensions, but only dispatch
     * below can switch prompts. Use one UI decision for this byte. */
    SessionTextInput mode = session_text_input(s, t->line, t->size);
    t->uppercase = mode.uppercase;
    t->keys = mode.keys;
    int result = terminal_receive(t, input, mode.secret);
    if (result > 0 || t->size != old_size) {
        connection_input(&c->clock, now);
    }
    apply_naws(c, NULL, old_width, old_height);
    if (result < 0 || secret_echo_refused(t, mode.secret)) {
        return INPUT_DISCONNECT;
    }
    if (!result) {
        return INPUT_CONTINUE;
    }
    dispatch_terminal_event(c, result, now);
    return INPUT_COMPLETE;
}

/* Test output space before asking the UI about a pending input hold.
 * Polling and decoding must agree, even after a tick produces new output. */
static int can_process_input(const Connection *c) {
    return output_ready(c) && session_ready(&c->app);
}

/* A buffered stop key takes priority over starting the next article. */
static int tick_interactive(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    if (allow_input && c->used && session_auto_read(s) && !handle_scan_input(c, now)) {
        return 0;
    }
    /* The stop key may have ended the scan. Only a stalled scan needs
     * the deadline-only path, and it still has to observe that change. */
    int blocked = (!allow_input && c->used) || !output_ready(c);
    if (blocked && session_auto_read(s)) {
        session_tick_deadlines(s, now);
    } else {
        session_tick(s, now);
    }
    return s->core.active;
}

/* Process at most one frame or terminal event per tick. On a decoder failure
 * the caller drops the entire buffer. Otherwise retain the unconsumed suffix. */
static int advance_interactive(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    terminal_set_text_encoding(&c->terminal, interactive_text(c));
    if (!tick_interactive(c, now, allow_input)) {
        return 0;
    }
    if (!allow_input || !can_process_input(c)) {
        return 1;
    }
    size_t consumed = 0;
    terminal_set_binary(&c->terminal, s->connection.binary);
    while (consumed < c->used) {
        unsigned char input = c->input[consumed++];
        InputStep step = s->connection.binary ? receive_frame_byte(c, input, now)
                                              : receive_text_byte(c, input, now);
        if (step == INPUT_DISCONNECT) {
            return 0;
        }
        if (step == INPUT_COMPLETE) {
            break;
        }
    }
    consume_input(c, consumed);
    return s->core.active;
}

/* Each mode reports whether to keep the connection. Only this dispatcher
 * releases the slot; returning from a Door or draining a transfer keeps it. */
static void advance(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    int keep;
    if (s->connection.door) {
        keep = door_advance(c, now, allow_input);
    } else if (s->connection.zmodem) {
        connection_input(&c->clock, now);
        keep = zadvance(c, now, allow_input);
    } else {
        keep = advance_interactive(c, now, allow_input);
    }
    if (!keep) {
        drop(c);
    }
}

static void discard_pending_input(Connection *c) {
    c->used = 0;
    discard_output(c);
    OPENSSL_cleanse(c->input, sizeof(c->input));
    terminal_clear(&c->terminal);
}

static void revoke_connection(Connection *c) {
    discard_pending_input(c);
    session_revoke(&c->app);
}

/* A delayed completion cannot lower the epoch or revive an earlier login.
 * Also check the live connections when the watermark is already current. */
static void apply_account_epoch(uint32_t user, uint32_t epoch) {
    if (!session_core_observe_epoch(&account_epochs, user, epoch)) {
        return;
    }
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        Connection *c = cursor.current;
        if (session_core_account_stale(&account_epochs, &c->app.core, user)) {
            revoke_connection(c);
        }
    }
}

/* Apply the secondary account first. A password change can retain only the
 * initiating session, validated by Session Core before we revoke its peers. */
static void apply_account_changes(const BoardResult *r) {
    apply_account_epoch(r->account_user2, r->account_epoch2);
    if (r->password_changed && r->account_user && r->account_user <= MEMBER_MAX) {
        Connection *owner = completion_slot(r);
        if (owner) {
            (void)session_core_password_epoch(&owner->app.core, r->session, r->account_user,
                                              r->account_epoch);
        }
    }
    apply_account_epoch(r->account_user, r->account_epoch);
}

/* Update notification settings on all connections before announcing delivery. */
static void apply_mail_changes(const BoardResult *r) {
    if (r->mail_notify_user) {
        ConnectionCursor cursor = {0};
        while (advance_cursor(&cursor)) {
            session_mail_notify_result(&cursor.current->app, r);
        }
    }
    if (r->mail_delivery) {
        ConnectionCursor cursor = {0};
        while (advance_cursor(&cursor)) {
            session_mail_arrived(&cursor.current->app, r->mail_delivery);
        }
    }
}

static void kick_chat_sessions(BoardResult *r) {
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        Connection *c = cursor.current;
        Session *s = &c->app;
        if (session_chat_kick_target(s, r->chat_kick_user)) {
            discard_pending_input(c);
            session_chat_kick(s);
            r->chat_kick_count++;
        }
    }
}

/* A transfer reply belongs to both a specific connection and a ZMODEM generation. */
static void complete_transfer(const BoardResult *r) {
    Connection *c = completion_slot(r);
    if (!c) {
        return;
    }
    if (!live_transport_matches(c, r) || !c->zhost || c->zgeneration != r->zcontrol) {
        return;
    }
    if (!r->revoked && !r->feedback.failed) {
        session_transfer_receipt(&c->app, r->feedback.downloaded_file);
    }
    if (r->revoked || !zhost_answer(c->zhost, r->text)) {
        drop(c);
    }
}

static void apply_session_reply(Connection *c, BoardResult *r) {
    if (session_core_auth_stale(&account_epochs, &c->app.core, r)) {
        revoke_connection(c);
        return;
    }
    if (r->auth > 0 && session_core_matches(&c->app.core, r)) {
        r->previous_login = userlog_last_login((uint32_t)r->auth);
    }
    session_result(&c->app, r, now_ms());
}

static void finish_ssh_auth(Connection *c, const BoardResult *r) {
    int accepted = r->auth > 0 && c->app.core.user == (uint32_t)r->auth && !c->app.core.closing;
    fprintf(stderr, "SSH auth %s slot=%d\n", accepted ? "accepted" : "rejected", r->slot);
    if (!ln_ssh_auth_result(c->ssh, accepted)) {
        drop(c);
    }
}

static void complete_session(BoardResult *r) {
    Connection *c = completion_slot(r);
    if (!c) {
        return;
    }
    /* Completion clears pending. Capture ownership first, then check the final identity. */
    int ssh_reply =
        c->ssh && ln_ssh_auth_pending(c->ssh) && session_core_matches_ssh_auth(&c->app.core, r);
    if (ssh_reply) {
        discard_output(c);
    }
    apply_session_reply(c, r);
    if (ssh_reply) {
        finish_ssh_auth(c, r);
    }
}

/* Reuse one worker result. Committed effects survive requester disconnect and
 * must reach their recipients before the originating session sees the reply. */
static void drain_board_results(void) {
    BoardResult completion;
    board_completion_drain();
    while (board_poll(&completion)) {
        service_result(&completion);
        if (completion.zcontrol) {
            complete_transfer(&completion);
            continue;
        }
        apply_mail_changes(&completion);
        if (completion.chat_kick_user) {
            kick_chat_sessions(&completion);
        }
        if (completion.chat_user) {
            chat_apply_preferences(completion.chat_user, &completion.chat_preferences);
        }
        apply_account_changes(&completion);
        complete_session(&completion);
    }
}

static int queue_time_notice(Connection *c, SessionNotice notice) {
    char message[900];
    return session_notice(&c->app, notice, 0, 0, 0, message, sizeof(message)) &&
           app_write(c, message, strlen(message));
}

/* Check the total budget before accepting input, even during a transfer. */
static int check_session_time(Connection *c, uint64_t now) {
    ConnectionState state = connection_state(c);
    ConnectionTime check = connection_time_check(&policy, &c->clock, &state, now);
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

static size_t receive_window(const Connection *c) {
    return connection_receive_window(c->used, CAP);
}

/* Plain sockets request POLLIN in watch_session. SSH checks after writing,
 * because a partial flush may already have relieved output backpressure. */
static size_t read_budget(const Connection *c, size_t window) {
    return connection_read_budget(window, c->pending.queued, sizeof(c->output));
}

/* Match the SSH channel contract: zero means try later, negative means
 * disconnect. A zero from the socket itself means EOF, never a retry. */
static int plain_progress(int count) {
    if (count > 0) {
        return count;
    }
    return count < 0 && retryable() ? 0 : -1;
}

static int write_pending(Connection *c) {
    const unsigned char *data = c->output + c->pending.head;
    size_t size = c->pending.queued;
    int written = c->ssh ? ln_ssh_write(c->ssh, data, size)
                         : plain_progress((int)send(c->fd, (const char *)data, (int)size, 0));
    if (written <= 0) {
        return written == 0;
    }
    if (!connection_output_consume(&c->pending, (size_t)written)) {
        return 0;
    }
    c->tx_bytes += (size_t)written;
    return 1;
}

static int read_available(Connection *c, size_t size) {
    unsigned char *data = c->input + c->used;
    int received = c->ssh ? ln_ssh_read(c->ssh, data, size)
                          : plain_progress((int)recv(c->fd, (char *)data, (int)size, 0));
    if (received < 0) {
        return 0;
    }
    c->used += (size_t)received;
    c->rx_bytes += (size_t)received;
    return 1;
}

static int exchange_ssh_bytes(Connection *c) {
    if (c->pending.queued && !write_pending(c)) {
        return 0;
    }
    /* Recheck pressure after the write. Control messages may still hold input. */
    if (c->ssh_input_held) {
        return 1;
    }
    size_t size = read_budget(c, receive_window(c));
    return !size || read_available(c, size);
}

/* Channel I/O can enqueue window changes. Apply them to both the session and
 * the current Door before consuming input. A backlog requests an immediate poll. */
static int advance_ssh(Connection *c, uint64_t now, int *timeout) {
    if (ln_ssh_ready(c->ssh) && !exchange_ssh_bytes(c)) {
        return 0;
    }
    LnSshPumpResult control = ln_ssh_pump(c->ssh, now);
    if (control == LN_SSH_CLOSED) {
        return 0;
    }
    unsigned columns, rows;
    if (ln_ssh_dimensions(c->ssh, &columns, &rows)) {
        apply_dimensions(&c->app, c->door, columns, rows);
    }
    c->ssh_input_held = control == LN_SSH_MORE_MESSAGES;
    if (c->ssh_input_held) {
        *timeout = 0;
    }
    if (ln_ssh_ready(c->ssh)) {
        advance(c, now, !c->ssh_input_held);
    }
    return 1;
}

/* Zero asks the caller to drop the connection. Input dispatch can already
 * have closed it, so never reuse the state snapshot taken before dispatch. */
static int advance_connection(Connection *c, uint64_t now, int *timeout) {
    if (!check_session_time(c, now)) {
        return 0;
    }
    if (c->ssh) {
        if (!advance_ssh(c, now, timeout)) {
            return 0;
        }
    } else {
        advance(c, now, 1);
    }
    if (c->fd == INVALID) {
        return 1;
    }
    ConnectionState state = connection_state(c);
    ConnectionDecision decision = connection_idle_check(&policy, &c->clock, &state, now);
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

/* Accepted sockets belong to the caller until the slot takes ownership.
 * Keep the raw descriptor open only if it can be attached immediately. */
static int prepare_accepted_socket(socket_t fd) {
    int slot = -1;
    for (int i = 0; i < SLOTS; i++) {
        if (connections[i].fd == INVALID) {
            slot = i;
            break;
        }
    }
    if (slot < 0 || shutdown_state.drain || next_id > CONTENT_ID_MAX || nonblock(fd)) {
        return -1;
    }
    /* Interactive commands and connector receipts must not wait for a delayed ACK. */
    int no_delay = 1;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&no_delay, sizeof(no_delay))) {
        return -1;
    }
    return slot;
}

static int start_terminal(Connection *c, LnSshServer *ssh) {
    if (ssh) {
        c->ssh = ln_ssh_accept(ssh, (int)c->fd, now_ms(), ssh_authenticate, c);
        if (!c->ssh) {
            return 0;
        }
    }
    if (!terminal_init(&c->terminal, ssh ? TERMINAL_PLAIN : terminal_mode, queue_bytes, c)) {
        return 0;
    }
    if (c->terminal.mode != TERMINAL_RAW &&
        !terminal_charset_set(&c->terminal.charset, default_encoding)) {
        fprintf(stderr, "terminal charset unavailable for new connection\n");
        return 0;
    }
    return 1;
}

typedef enum { START_READY, START_REJECTED, START_LOG_FAILED } ConnectionStart;

/* The caller owns the attached socket and rolls back any partial startup. */
static ConnectionStart start_connection(int slot, LnSshServer *ssh, const SessionUiConfig *ui) {
    Connection *c = &connections[slot];
    if (!start_terminal(c, ssh)) {
        return START_REJECTED;
    }

    SessionIO io = {c, app_write, online, app_drained};
    (void)session_init_ui(&c->app, io, next_id++, slot, board_enabled, member_mode, menu_mode,
                          default_language, ui);
    if (!c->app.core.active) {
        return START_REJECTED;
    }
    /* SSH retains its historical RAW log label. */
    const char *transport = !ssh && terminal_mode == TERMINAL_TELNET ? "TELNET" : "RAW";
    if (!userlog_connect(slot, transport, now_ms())) {
        fprintf(stderr, "userlog: connection write failed\n");
        return START_LOG_FAILED;
    }
    c->userlog_registered = 1;
    c->clock.started = c->clock.last_input = now_ms();
    c->app.connection.zmodem_available = zhelper != NULL;
    c->app.connection.restore_charset = restore_charset;
    if (shutdown_state.at) {
        unsigned remaining = connection_shutdown_remaining(&shutdown_state, now_ms());
        session_notify(&c->app, MSG_SHUTDOWN_NOTICE, remaining, shutdown_state.reason);
    }
    vault_worker_session(slot, c->app.core.id, 1);
    return START_READY;
}

static int accept_connection(socket_t listener, LnSshServer *ssh, const SessionUiConfig *ui) {
    struct sockaddr_in peer;
    socklen_t peer_size = sizeof(peer);
    socket_t fd = accept(listener, (struct sockaddr *)&peer, &peer_size);
    if (fd == INVALID) {
        return 1;
    }
    int slot = prepare_accepted_socket(fd);
    if (slot < 0) {
        close_socket(fd);
        return 1;
    }
    Connection *c = &connections[slot];
    c->fd = fd;
    char address[48];
    if (inet_ntop(AF_INET, &peer.sin_addr, address, sizeof(address))) {
        snprintf(c->peer, sizeof(c->peer), "%s:%u", address, (unsigned)ntohs(peer.sin_port));
    }
    ConnectionStart result = start_connection(slot, ssh, ui);
    if (result != START_READY) {
        drop(c);
    }
    /* A failed connection log write stops the server. Other rejections are local. */
    return result != START_LOG_FAILED;
}

/* Nonnegative slots identify existing connections. Negative slots identify
 * listeners or wake the loop for work handled on the next iteration. */
enum {
    POLL_CAP = CONNECTION_MAX + 3 + ZMODEM_MAX,
    WAKE_BOARD = -1,
    WAKE_SSH = -2,
    WAKE_TRANSFER = -3,
    WAKE_LISTENER = -4
};
typedef struct {
    pollfd_t fds[POLL_CAP];
    int slots[POLL_CAP];
    unsigned count;
    int timeout;
} RuntimePoll;

static void watch_socket(RuntimePoll *poll, socket_t fd, short events, int slot) {
    unsigned index = poll->count++;
    /* Initialize the whole active entry, including revents, on each pass. */
    poll->fds[index] = (pollfd_t){.fd = fd, .events = events};
    poll->slots[index] = slot;
}

/* SSH still needs transport control messages while application input is paused.
 * The channel's output queue is drained separately in advance_ssh. */
static short socket_interests(const Connection *c, size_t window) {
    if (c->ssh) {
        return ln_ssh_wants_write(c->ssh) ? POLLIN | POLLOUT : POLLIN;
    }
    short events = c->pending.queued ? POLLOUT : 0;
    if (!c->app.core.closing && read_budget(c, window)) {
        events |= POLLIN;
    }
    return events;
}

static void watch_session(RuntimePoll *poll, int slot, uint64_t now) {
    Connection *c = &connections[slot];
    Session *s = &c->app;
    size_t window = receive_window(c);
    if (connection_poll_drop(s->core.closing, c->pending.queued, window, c->ssh_input_held,
                             s->connection.zmodem)) {
        drop(c);
        return;
    }
    if (s->connection.zmodem) {
        /* Only the next transfer pump may consume a request between chunks. */
        int control = zhost_control_fd(c->zhost);
        if (control >= 0) {
            watch_socket(poll, control, POLLIN, WAKE_TRANSFER);
        }
    }
    int input_ready = c->used && can_process_input(c);
    poll->timeout = connection_poll_timeout(poll->timeout, s->connection.zmodem, input_ready,
                                            s->core.wake, now);
    watch_socket(poll, c->fd, socket_interests(c, window), slot);
}

static int prepare_poll(RuntimePoll *poll, socket_t listener, LnSshServer *ssh) {
    poll->count = 0;
    watch_socket(poll, listener, POLLIN, WAKE_LISTENER);
    if (ssh) {
        watch_socket(poll, ln_ssh_listener(ssh), POLLIN, WAKE_SSH);
    }
    int notification = board_completion_fd();
    if (notification >= 0) {
        watch_socket(poll, notification, POLLIN, WAKE_BOARD);
    }
    uint64_t now = now_ms();
    poll->timeout = 50;
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        Connection *c = cursor.current;
        if (!userlog_update(cursor.slot, c->app.core.user, now) || !userlog_maintain()) {
            fprintf(stderr, "userlog: write failed\n");
            return 0;
        }
        if (!advance_connection(c, now, &poll->timeout)) {
            drop(c);
            continue;
        }
        /* A command may have closed this session during the advance. */
        if (c->fd == INVALID) {
            continue;
        }
        if (!userlog_update(cursor.slot, c->app.core.user, now)) {
            return 0;
        }
        watch_session(poll, cursor.slot, now);
    }
    return 1;
}

/* SSH channel I/O runs in advance_ssh. Plain sockets flush before reading,
 * including when the peer hangs up in the same poll cycle. */
static int exchange_plain_bytes(Connection *c, short events) {
    if ((events & POLLOUT) && !write_pending(c)) {
        return 0;
    }
    return !(events & POLLIN) || read_available(c, receive_window(c));
}

static void handle_socket(Connection *c, short events) {
    int failed = events & (POLLERR | POLLNVAL);
    if (!failed && !c->ssh) {
        failed = !exchange_plain_bytes(c, events);
    }
    if (failed || (events & POLLHUP)) {
        drop(c);
    }
}

static void drain_sessions(uint64_t clock) {
    notify_all(MSG_SHUTDOWN_STOPPING, 0, "");
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        Connection *c = cursor.current;
        if (c->app.connection.zmodem || c->app.connection.binary) {
            drop(c);
        } else {
            session_tick(&c->app, clock);
            c->app.core.closing = 1;
        }
    }
}

/* Finish existing sockets before reusing a slot, regardless of where the
 * listeners appear in the poll array. Plain accepts still precede SSH. */
static int dispatch_poll(const RuntimePoll *poll, socket_t listener, LnSshServer *ssh,
                         const SessionUiConfig *ui) {
    int plain_ready = 0;
    int ssh_ready = 0;
    for (unsigned i = 0; i < poll->count; i++) {
        int slot = poll->slots[i];
        short events = poll->fds[i].revents;
        if (slot >= 0) {
            handle_socket(&connections[slot], events);
        } else if (slot == WAKE_LISTENER) {
            plain_ready = events & POLLIN;
        } else if (slot == WAKE_SSH) {
            ssh_ready = events & POLLIN;
        }
    }
    if (plain_ready && !accept_connection(listener, NULL, ui)) {
        return 0;
    }
    if (ssh && ssh_ready) {
        return accept_connection((socket_t)ln_ssh_listener(ssh), ssh, ui);
    }
    return 1;
}

/* Finish the prepared part of the poll cycle on a log failure. Existing
 * sockets are serviced before accepting either listener into a free slot. */
static int run_event_loop(socket_t listener, LnSshServer *ssh, const SessionUiConfig *ui) {
    int result = 0;
    while (!stopping) {
        uint64_t clock = now_ms();
        ShutdownDecision shutdown = connection_shutdown_step(&shutdown_state, clock);
        if (shutdown == SHUTDOWN_DRAIN) {
            drain_sessions(clock);
        }
        if (shutdown == SHUTDOWN_STOP) {
            stopping = 1;
            break;
        }
        zhost_reap(now_ms());
        drain_board_results();
        doors_reap();
        RuntimePoll events;
        if (!prepare_poll(&events, listener, ssh)) {
            result = 1;
            stopping = 1;
        }
        if (poll_sockets(events.fds, events.count, events.timeout) < 0) {
            if (retryable()) {
                continue;
            }
            return 1;
        }
        if (!dispatch_poll(&events, listener, ssh, ui)) {
            result = 1;
            stopping = 1;
            break;
        }
    }
    return result;
}

/* Startup options borrow their strings from argv for the life of the server.
 * The defaults for menu and help files remain optional until explicitly set. */
typedef struct {
    const char *doors_path, *ssh_keys, *help_directory, *user_log, *chat_log;
    const char *limits_path, *database_path, *zone, *site_info, *site_bye;
    const char *ui_policy, *ui_default, *ui_allowed, *login_directory;
    const char *display_standard, *display_local, *language_tag;
    const char *id_prefix, *id_first, *banner_path, *menu_directory;
    const char *bind_address, *vault_directory;
    const char *board_file, *members_file, *catalog_file;
    const char *admins_path, *link_accounts_path;
    char chat_default[4096];
    unsigned id_digits;
    int help_required, menu_required, structured_database, display_ansi, check_display;
} RuntimeOptions;

static int apply_flag(RuntimeOptions *options, const char *name) {
    if (!strcmp(name, "--rtbbs-member-policy")) {
        members_rtbbs_policy = 1;
    } else if (!strcmp(name, "--userlog-public")) {
        userlog_public = 1;
    } else if (!strcmp(name, "--display-ansi")) {
        options->display_ansi = 1;
    } else if (!strcmp(name, "--check-display-resources")) {
        options->check_display = 1;
    } else if (!strcmp(name, "--menu")) {
        menu_mode = 1;
    } else if (!strcmp(name, "--telnet")) {
        terminal_mode = TERMINAL_TELNET;
    } else {
        return 0;
    }
    return 1;
}

/* Repeated options replace the path, but --database does not clear a
 * previously selected --database-structured mode. */
static int store_argument(RuntimeOptions *options, LnSshConfig *ssh, const char *name,
                          const char *value) {
    struct {
        const char *name;
        const char **target;
        int *selected;
    } const arguments[] = {
        {"--ssh-bind", &ssh->bind, NULL},
        {"--ssh-host-key", &ssh->host_key, NULL},
        {"--ssh-member-keys", &options->ssh_keys, NULL},
        {"--database-structured", &options->database_path, &options->structured_database},
        {"--database", &options->database_path, NULL},
        {"--limits", &options->limits_path, NULL},
        {"--sysinfo", &options->site_info, NULL},
        {"--goodbye", &options->site_bye, NULL},
        {"--timezone", &options->zone, NULL},
        {"--doors", &options->doors_path, NULL},
        {"--user-log", &options->user_log, NULL},
        {"--chat-log", &options->chat_log, NULL},
        {"--id-first", &options->id_first, NULL},
        {"--id-prefix", &options->id_prefix, NULL},
        {"--zmodem-helper", &zhelper, NULL},
        {"--admins", &options->admins_path, NULL},
        {"--link-accounts", &options->link_accounts_path, NULL},
        {"--vault-dir", &options->vault_directory, NULL},
        {"--bind", &options->bind_address, NULL},
        {"--login-text-dir", &options->login_directory, NULL},
        {"--banner", &options->banner_path, NULL},
        {"--help-dir", &options->help_directory, &options->help_required},
        {"--menu-dir", &options->menu_directory, &options->menu_required},
        {"--ui-policy", &options->ui_policy, NULL},
        {"--ui-default", &options->ui_default, NULL},
        {"--ui-allow", &options->ui_allowed, NULL},
        {"--display-dir", &options->display_standard, NULL},
        {"--display-local-dir", &options->display_local, NULL},
        {"--lang", &options->language_tag, NULL},
    };
    for (size_t i = 0; i < sizeof(arguments) / sizeof(arguments[0]); i++) {
        if (strcmp(name, arguments[i].name)) {
            continue;
        }
        *arguments[i].target = value;
        if (arguments[i].selected) {
            *arguments[i].selected = 1;
        }
        return 1;
    }
    return 0;
}

static int invalid_option(void) {
    fprintf(
        stderr,
        "invalid option; use --zmodem-helper FILE, --vault-dir DIR, --bind IPv4, --menu-dir DIR, --menu, --telnet, --lang TAG and/or --admins FILE\n");
    return 0;
}

/* These two historical options have distinct syntax. In particular, leading
 * whitespace is accepted for idle seconds, but an initial sign is rejected. */
static int set_idle_seconds(ConnectionPolicy *target, const char *value) {
    char *tail;
    unsigned long seconds = strtoul(value, &tail, 10);
    int valid = *value && !*tail && *value != '-' && *value != '+';
    if (!valid || !connection_set_idle_limit(target, seconds)) {
        fprintf(stderr, "idle-seconds: use 0..%d\n", CONNECTION_MAX_SECONDS);
        return 0;
    }
    return 1;
}

static int set_level_seconds(ConnectionPolicy *target, const char *value) {
    unsigned level;
    unsigned seconds;
    int consumed = 0;
    if (sscanf(value, "%u:%u%n", &level, &seconds, &consumed) != 2 || value[consumed]) {
        return 0;
    }
    return connection_set_level_limit(target, level, seconds);
}

static int apply_limit(LnSshConfig *ssh, const char *name, const char *value) {
    if (!strcmp(name, "--level-seconds")) {
        return set_level_seconds(&policy, value);
    }
    if (!strcmp(name, "--idle-seconds")) {
        return set_idle_seconds(&policy, value);
    }

    /* Update just the selected destination after validation. The two pointer
     * types need not be compatible, even on systems where both are 32 bits. */
    static const char count_error[] = "invalid count limit\n";
    const struct {
        const char *name;
        uint32_t maximum;
        const char *error;
        uint32_t *fixed;
        unsigned *native;
    } limits[] = {
        {"--max-articles", CONTENT_ID_MAX, count_error, .fixed = &limit_articles},
        {"--max-mail", CONTENT_ID_MAX, count_error, .fixed = &limit_mail},
        {"--max-user-posts", CONTENT_ID_MAX, count_error, .fixed = &limit_user_posts},
        {"--ssh-port", 65535, NULL, .native = &ssh->port},
        {"--ssh-attempts", 65535, NULL, .native = &ssh->attempts},
        {"--ssh-timeout", 65535, NULL, .native = &ssh->timeout},
        {"--gather-count", 1000, "gather-count: 0..1000 required\n", .native = &gather_limit},
        {"--userlog-keep", 1000000, NULL, .native = &userlog_keep},
        {"--time-warning", 1000000, NULL, .fixed = &policy.warning_seconds},
        {"--time-grace", 1000000, NULL, .fixed = &policy.grace_seconds},
    };
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); i++) {
        if (strcmp(name, limits[i].name)) {
            continue;
        }
        uint32_t number;
        if (!decimal_bounded_field(value, 0, limits[i].maximum, &number)) {
            if (limits[i].error) {
                fputs(limits[i].error, stderr);
            }
            return 0;
        }
        if (limits[i].fixed) {
            *limits[i].fixed = number;
        } else {
            *limits[i].native = number;
        }
        return 1;
    }
    return invalid_option();
}

/* The NULL-terminated choices are in Member Core mode order. Apply each
 * accepted option immediately, including repeats, and stop on the first error. */
static int set_member_choice(const char *value, const char *const choices[], void (*apply)(int),
                             const char *error) {
    for (int mode = 0; choices[mode]; mode++) {
        if (!strcmp(value, choices[mode])) {
            apply(mode);
            return 1;
        }
    }
    fputs(error, stderr);
    return 0;
}

static int set_startup_charset(const char *value) {
    TerminalCharset probe = {0};
    if (!terminal_encoding_parse(value, &default_encoding) ||
        !terminal_charset_set(&probe, default_encoding)) {
        return 0;
    }
    terminal_charset_close(&probe);
    return 1;
}

static int apply_value(RuntimeOptions *options, LnSshConfig *ssh, const char *name,
                       const char *value) {
    /* Each service owns its validation and state. Apply one value at a time
     * so repeated flags and conflicting socket paths retain their order. */
    static const struct {
        const char *name;
        int (*apply)(const char *);
        const char *error;
    } services[] = {
        {"--areapc88-isolation-socket", doors_areapc88_config,
         "AREA-PC88 requires FreeBSD and a valid, distinct socket path\n"},
        {"--door-isolation-socket", doors_isolation_config,
         "Door isolation unsupported or invalid socket\n"},
        {"--disable", board_disable_feature, "disable: chat|mail|vault required\n"},
        {"--display-theme", session_display_default_theme, "invalid --display-theme\n"},
        {"--charset", set_startup_charset,
         "invalid --charset: use an available UTF-8, CP932, Shift_JIS or EUC-JP converter\n"},
    };
    if (store_argument(options, ssh, name, value)) {
        return 1;
    }
    for (size_t i = 0; i < sizeof(services) / sizeof(*services); i++) {
        if (strcmp(name, services[i].name)) {
            continue;
        }
        if (!services[i].apply(value)) {
            fputs(services[i].error, stderr);
            return 0;
        }
        return 1;
    }
    if (!strcmp(name, "--registration-form")) {
        static const char *const forms[] = {"simple", "detailed", NULL};
        return set_member_choice(value, forms, members_registration_form,
                                 "registration-form: simple|detailed required\n");
    } else if (!strcmp(name, "--id-digits")) {
        if (value[0] < '1' || value[0] > '8' || value[1]) {
            return 0;
        }
        options->id_digits = (unsigned)(value[0] - '0');
    } else if (!strcmp(name, "--id-mode")) {
        static const char *const ids[] = {"free", "auto", NULL};
        return set_member_choice(value, ids, members_id_mode, "id-mode: free|auto required\n");
    } else if (!strcmp(name, "--registration")) {
        static const char *const modes[] = {"open", "approval", "closed", NULL};
        return set_member_choice(value, modes, members_registration,
                                 "registration: open|approval|closed required\n");
    } else {
        return apply_limit(ssh, name, value);
    }
    return 1;
}

/* Consume only the leading options. A value can itself start with "--".
 * Return the number consumed, or -1 after the first rejected argument. */
static int parse_options(RuntimeOptions *options, LnSshConfig *ssh, int argc, char **argv) {
    int i = 1;
    while (i < argc && !strncmp(argv[i], "--", 2)) {
        const char *name = argv[i++];
        if (apply_flag(options, name)) {
            continue;
        }
        if (i == argc) {
            invalid_option();
            return -1;
        }
        if (!apply_value(options, ssh, name, argv[i++])) {
            return -1;
        }
    }
    return i - 1;
}

/* A strict check must validate the requested catalogs without loading stock
 * menus or trying the standard directory on its own. Only startup can recover. */
static int prepare_catalog(const RuntimeOptions *options, SessionUiConfig *ui, const char *program,
                           int argc, int *allow_fallback) {
    const char *standard = options->display_standard;
    const char *local = options->display_local;
    int ready = 1;
    *allow_fallback = 0;
    if (options->check_display || standard || local) {
        ready = session_display_configure(ui, standard, local);
    }
    if (options->check_display) {
        if (argc != 1 || (!standard && !local)) {
            fprintf(
                stderr,
                "usage: runtime --check-display-resources [--display-dir DIR] [--display-local-dir DIR]\n");
            return 0;
        }
        return ready;
    }
    if (!ready) {
        *allow_fallback = 1;
        if (standard && local && session_display_configure(ui, standard, NULL)) {
            fprintf(stderr, "display resources: using standard display without local overrides\n");
        } else {
            fprintf(stderr, "display resources: using existing display and legacy text files\n");
        }
    }
    session_display_configure_stock(program, options->display_ansi);
    return 1;
}

/* Return an exit status. Checking stops before Door, storage or network setup. */
static int configure_presentation(const RuntimeOptions *options, SessionUiConfig *ui,
                                  const char *program, int argc) {
    if (!session_ui_configure(ui, options->ui_policy, options->ui_default, options->ui_allowed)) {
        fprintf(stderr, "invalid UI policy/default/allowlist\n");
        return 2;
    }
    char canonical_tag[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_tag(options->language_tag, canonical_tag)) {
        fprintf(stderr, "invalid option: invalid --lang (malformed language tag)\n");
        return 2;
    }
    int allow_fallback;
    if (!prepare_catalog(options, ui, program, argc, &allow_fallback)) {
        return 2;
    }
    int lang_ready =
        session_display_default_language(canonical_tag, &default_language, allow_fallback);
    if (!lang_ready) {
        fprintf(stderr,
                "invalid option: invalid --lang (language is unsupported or not registered)\n");
        return 2;
    }
    if (options->check_display) {
        puts("display resources: OK");
    } else if (lang_ready == DISPLAY_LANGUAGE_FALLBACK) {
        fprintf(stderr,
                "display resources: using an available language until the catalog is fixed\n");
    }
    return 0;
}

static int prepare_endpoint(const RuntimeOptions *options, const char *program, int argc,
                            char **argv, struct sockaddr_in *addr) {
    char *end = NULL;
    if (options->doors_path && !door_lock_init(program)) {
        fprintf(stderr, "Door lock helper missing or unsafe\n");
        return 2;
    }
    if (!doors_config(options->doors_path)) {
        fprintf(stderr, "invalid doors configuration\n");
        return 2;
    }
    long port = (argc >= 2 && argc <= 5) ? strtol(argv[1], &end, 10) : -1;
    if (port < 0 || port > 65535 || !end || end == argv[1] || *end) {
        fprintf(
            stderr,
            "usage: runtime [--ui-policy FIXED|MEMBERS|ALL] [--ui-default NAME] [--ui-allow NAME,...] [--ssh-port PORT --ssh-host-key FILE] [--ssh-bind IPv4] [--ssh-member-keys FILE] [--ssh-attempts N] [--ssh-timeout SECONDS] [--database FILE | --database-structured FILE] [--level-seconds LEVEL:SECONDS] [--time-warning N] [--time-grace N] [--userlog-public] [--userlog-keep N] [--idle-seconds N] [--user-log FILE|-] [--gather-count N] [--chat-log FILE|-] [--max-articles N] [--max-mail N] [--max-user-posts N] [--banner FILE] [--disable chat|mail|vault] [--registration open|approval|closed] [--id-mode free|auto] [--id-prefix PREFIX] [--id-digits 1..8] [--id-first NAME] [--rtbbs-member-policy] [--login-text-dir DIR] [--registration-form simple|detailed] [--door-isolation-socket FILE] [--areapc88-isolation-socket FILE] [--doors FILE] [--link-accounts FILE] [--zmodem-helper FILE] [--vault-dir DIR] [--bind IPv4] [--menu] [--menu-dir DIR] [--help-dir DIR] [--display-dir DIR] [--display-local-dir DIR] [--display-ansi] [--display-theme default|contrast|monochrome] [--telnet] [--charset NAME] [--lang TAG] [--admins FILE] PORT [BOARD_FILE [MEMBERS_FILE [CATALOG_FILE]]] (default bind: 127.0.0.1)\n");
        return 2;
    }
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) {
        return 1;
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    memset(addr, 0, sizeof(*addr));
    addr->sin_family = AF_INET;
    if (inet_pton(AF_INET, options->bind_address, &addr->sin_addr) != 1) {
        fprintf(stderr, "invalid --bind address: use a numeric IPv4 address\n");
        return 2;
    }
    addr->sin_port = htons((unsigned short)port);
    return 0;
}

static int prepare_services(const RuntimeOptions *options) {
    if (zhelper && !zhost_supported(zhelper)) {
        fprintf(stderr, "zmodem: requires an executable absolute helper path on POSIX\n");
        return 2;
    }
    if (!menu_load(options->menu_directory, options->menu_required) ||
        !help_load(options->help_directory, options->help_required)) {
        return 2;
    }
    if (!members_id_format(options->id_prefix, options->id_digits) ||
        !members_first_id(options->id_first)) {
        fprintf(stderr, "invalid ID format\n");
        return 2;
    }
    if (options->database_path) {
        if (!(options->structured_database ? storage_init_structured(options->database_path)
                                           : storage_init(options->database_path))) {
            fprintf(stderr, "database: cannot open/lock/validate\n");
            return 2;
        }
        atexit(storage_shutdown);
    }
    if (options->limits_path && !ln_limits_load(options->limits_path)) {
        fprintf(stderr, "limits: invalid configuration\n");
        return 2;
    }
    slot_capacity = (int)ln_limit_default("CONNECTIONS", CONNECTION_MAX, CONNECTION_DEFAULT);
    connections = calloc((size_t)slot_capacity, sizeof(*connections));
    if (!connections) {
        fprintf(stderr, "cannot allocate connection slots\n");
        return 1;
    }
    return 0;
}

static int configure_timezone(const char *zone) {
    if (strcmp(zone, "UTC")) {
        char zonefile[512];
        if (!*zone || *zone == '/' || strstr(zone, "..") ||
            strspn(zone, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/_+-") !=
                strlen(zone) ||
            snprintf(zonefile, sizeof(zonefile), "/usr/share/zoneinfo/%s", zone) >=
                (int)sizeof(zonefile)) {
            return 2;
        }
        FILE *zf = fopen(zonefile, "rb");
        if (!zf) {
            fprintf(stderr, "timezone: unknown IANA zone\n");
            return 2;
        }
        char magic[4];
        int valid = fread(magic, 1, 4, zf) == 4 && !memcmp(magic, "TZif", 4);
        fclose(zf);
        if (!valid) {
            return 2;
        }
    }
#ifdef _WIN32
    if (_putenv_s("TZ", zone)) {
        return 2;
    }
    _tzset();
#else
    if (setenv("TZ", zone, 1)) {
        return 2;
    }
    tzset();
#endif
    return 0;
}

static int load_site_services(const RuntimeOptions *options) {
    if (!site_load(options->site_info, options->site_bye)) {
        fprintf(stderr, "site messages: invalid UTF-8 or unreadable file\n");
        return 2;
    }
    if (!login_text_load(options->login_directory)) {
        fprintf(stderr, "invalid login text files\n");
        return 2;
    }
    if (!banner_load(options->banner_path)) {
        fprintf(stderr, "banner: invalid UTF-8 or unreadable file\n");
        return 2;
    }
    if (options->vault_directory &&
        (!options->members_file || !vault_bridge_open(options->vault_directory))) {
        fprintf(stderr, "vault: requires initialized directory and board/member files\n");
        return 2;
    }
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    if (options->admins_path && !options->members_file) {
        fprintf(stderr, "admins: requires board and member files\n");
        return 2;
    }
    if (options->link_accounts_path &&
        (!options->members_file || !board_link_config(options->link_accounts_path))) {
        fprintf(stderr, "link: invalid board/account allowlist\n");
        return 2;
    }
    return 0;
}

static int start_ssh(const RuntimeOptions *options, LnSshConfig *ssh, LnSshServer **server) {
    if (ssh->port) {
        struct in_addr ssh_addr;
        if (!options->members_file || !ssh->host_key ||
            inet_pton(AF_INET, ssh->bind, &ssh_addr) != 1) {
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

static int log_disabled(const char *path) {
    return path && !strcmp(path, "-");
}

static int open_startup_user_log(const RuntimeOptions *options) {
    if (!board_enabled || log_disabled(options->user_log)) {
        return 1;
    }
    if (options->user_log) {
        return userlog_open_file(options->user_log);
    }
    return userlog_open(options->members_file ? options->members_file : options->board_file);
}

/* Build the default before checking the chat switch. An overlong path is
 * a configuration error even when chat is disabled. */
static int resolve_chat_log_path(RuntimeOptions *options) {
    if (options->chat_log || !options->members_file) {
        return 1;
    }
    int length = snprintf(options->chat_default, sizeof(options->chat_default), "%s.chatlog",
                          options->members_file);
    if (length < 0 || (size_t)length >= sizeof(options->chat_default)) {
        return 0;
    }
    options->chat_log = options->chat_default;
    return 1;
}

static int start_board_services(RuntimeOptions *options) {
    const char *members = options->members_file;
    if (options->board_file) {
        if (!board_start_config(options->board_file, members, options->catalog_file,
                                options->admins_path)) {
            return 1;
        }
        board_enabled = 1;
        member_mode = members != NULL;
    }
    if (!open_startup_user_log(options)) {
        fprintf(stderr, "userlog: cannot open/lock/validate\n");
        board_stop();
        return 1;
    }
    if (!resolve_chat_log_path(options)) {
        return 2;
    }
    const char *chat_path = options->chat_log;
    if (chat_path && !log_disabled(chat_path) && board_feature_enabled("chat") &&
        !chat_log_open(chat_path)) {
        fprintf(stderr, "chat log: cannot open/lock/validate\n");
        board_stop();
        return 1;
    }
    return 0;
}

/* Publish the descriptor only after all setup steps succeed. listener_error
 * captures the OS error before closing a partially configured socket. */
static int open_listener(struct sockaddr_in addr, const char *bind_address, socket_t *out) {
    for (int i = 0; i < SLOTS; i++) {
        connections[i].fd = INVALID;
    }
    socket_t listener = socket(AF_INET, SOCK_STREAM, 0);
    unsigned requested_port = (unsigned)ntohs(addr.sin_port);
    if (listener == INVALID) {
        return listener_error(listener, "socket", bind_address, requested_port);
    }
#ifndef _WIN32
    /* Rebind after our closed connections enter TIME_WAIT. Do not use
     * SO_REUSEPORT: a second live server must still fail to bind. Winsock's
     * SO_REUSEADDR has different exclusivity semantics, so leave it unchanged. */
    int reuse_address = 1;
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse_address, sizeof(reuse_address))) {
        return listener_error(listener, "setsockopt(SO_REUSEADDR)", bind_address, requested_port);
    }
#endif
    if (nonblock(listener)) {
        return listener_error(listener, "nonblock", bind_address, requested_port);
    }
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr))) {
        return listener_error(listener, "bind", bind_address, requested_port);
    }
    if (listen(listener, SLOTS)) {
        return listener_error(listener, "listen", bind_address, requested_port);
    }
#ifdef _WIN32
    int addrlen = sizeof(addr);
#else
    socklen_t addrlen = sizeof(addr);
#endif
    if (getsockname(listener, (struct sockaddr *)&addr, &addrlen)) {
        return listener_error(listener, "getsockname", bind_address, requested_port);
    }
    service_port = (unsigned)ntohs(addr.sin_port);
    printf("LISTEN %s %u\n", bind_address, service_port);
    fflush(stdout);
    *out = listener;
    return 0;
}

static void stop_services(socket_t listener, LnSshServer *ssh_server) {
    ConnectionCursor cursor = {0};
    while (advance_cursor(&cursor)) {
        drop(cursor.current);
    }
    free(connections);
#ifndef _WIN32
    for (int i = 0; i < 25 && (zhost_pending() || doors_pending()); i++) {
        zhost_reap(now_ms());
        doors_reap();
        struct timespec pause = {0, 100000000};
        nanosleep(&pause, NULL);
    }
#endif
    ln_ssh_server_free(ssh_server);
    close_socket(listener);
    userlog_close();
    board_stop();
    vault_bridge_close();
    chat_log_close();
#ifdef _WIN32
    WSACleanup();
#endif
}

/** Initialize site data and policy only after validating the listening endpoint. */
static int initialize_site(RuntimeOptions *options, int argc, char **argv) {
    /* prepare_endpoint validated the number of positional arguments. Keep
     * an explicitly empty path distinct from an omitted file. */
    options->board_file = argc >= 3 ? argv[2] : NULL;
    options->members_file = argc >= 4 ? argv[3] : NULL;
    options->catalog_file = argc == 5 ? argv[4] : NULL;
    int result = prepare_services(options);
    if (result) {
        return result;
    }
    result = configure_timezone(options->zone);
    if (result) {
        return result;
    }
    return load_site_services(options);
}

/** Own both listener handles from startup through event-loop shutdown. */
static int serve(RuntimeOptions *options, LnSshConfig *ssh_config, const SessionUiConfig *ui_config,
                 struct sockaddr_in addr) {
    LnSshServer *ssh_server = NULL;
    socket_t listener = INVALID;
    int result = start_ssh(options, ssh_config, &ssh_server);
    if (result) {
        return result;
    }
    result = start_board_services(options);
    if (result) {
        return result;
    }
    result = open_listener(addr, options->bind_address, &listener);
    if (result) {
        return result;
    }
    if (ssh_server) {
        printf("SSH LISTEN %s %u\n", ssh_config->bind, ssh_config->port);
        fflush(stdout);
    }
    result = run_event_loop(listener, ssh_server, ui_config);
    stop_services(listener, ssh_server);
    return result || log_failed;
}

int main(int argc, char **argv) {
    const char *program = argv[0];
    LnSshConfig ssh_config = {.bind = "127.0.0.1", .attempts = 6, .timeout = 60};
    SessionUiConfig ui_config = session_ui_default();
    RuntimeOptions options = {
        .help_directory = "help",
        .zone = "UTC",
        .site_info = "sysinfo.txt",
        .site_bye = "goodbye.txt",
        .ui_policy = "FIXED",
        .ui_default = "rtbbs",
        .ui_allowed = "rtbbs",
        .login_directory = ".",
        .language_tag = "ja",
        .id_prefix = "u",
        .id_first = "",
        .id_digits = 6,
        .banner_path = "banner.txt",
        .menu_directory = "menus",
        .bind_address = "127.0.0.1",
    };
    int consumed = parse_options(&options, &ssh_config, argc, argv);
    if (consumed < 0) {
        return 2;
    }
    argc -= consumed;
    argv += consumed;
    int result = configure_presentation(&options, &ui_config, program, argc);
    if (result || options.check_display) {
        return result;
    }
    struct sockaddr_in addr;
    result = prepare_endpoint(&options, program, argc, argv, &addr);
    if (result) {
        return result;
    }
    result = initialize_site(&options, argc, argv);
    if (result) {
        return result;
    }
    return serve(&options, &ssh_config, &ui_config, addr);
}
