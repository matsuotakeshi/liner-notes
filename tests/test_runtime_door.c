/* Record lifecycle calls without starting a program or opening a PTY. The
 * stream and Door Core tests exercise the real byte and catalog policies. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_door.h"
#include "runtime_stream.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Door {
    int done;
};
static Door game;
static BoardResult result;
static RuntimePeers peers;
static RuntimeStreamResult input;
static DoorRequestError launch_error;
static int select_frontend, notice_ok;
static char events[64];
static size_t used;

static void record(char event) {
    assert(used + 1 < sizeof(events));
    events[used++] = event;
    events[used] = '\0';
}

static void expect(const char *sequence) {
    assert(!strcmp(events, sequence));
    used = 0;
    events[0] = '\0';
}

static uint64_t sample_time(void) {
    record('T');
    return 700;
}

void doors_listing(unsigned level, DoorListing *listing) {
    assert(level == 2 && !listing->count);
    listing->games[0] = (DoorSummary){.id = 26, .seconds = 60, .title = "Example"};
    listing->count = 1;
    record('L');
}

Door *door_start(unsigned id, unsigned level, uint32_t user, const char *login, unsigned columns,
                 unsigned rows, uint64_t now, unsigned long session, uint32_t epoch,
                 int terminal_select, DoorRequestError *error) {
    assert(id == 26 && level == 2 && user == 42 && !strcmp(login, "player"));
    assert(columns == 90 && rows == 34 && now == 700 && session == 71 && epoch == 8);
    assert(terminal_select == select_frontend);
    record('S');
    *error = launch_error;
    return launch_error ? NULL : &game;
}

int door_pump(Door *door, ByteSink sink, void *context, uint64_t now) {
    assert(door == &game && sink == runtime_stream_write && now == 701);
    assert(context == runtime_peers_at(&peers, 1));
    record('P');
    return door->done;
}

void door_stop(Door *door) {
    assert(door == &game);
    record('X');
}

int runtime_stream_prepare(Connection *c) {
    assert(c->door == &game && c->app.connection.door);
    record('B');
    return !c->app.core.closing;
}

int runtime_stream_write(void *context, const unsigned char *bytes, size_t size) {
    (void)context;
    (void)bytes;
    (void)size;
    return 1;
}

RuntimeStreamResult runtime_stream_forward(Connection *c, RuntimeStreamTarget target,
                                           uint64_t now, int allow_input) {
    assert(c->door == &game && target == RUNTIME_STREAM_DOOR && now == 701);
    record(allow_input ? 'I' : 'H');
    return input;
}

void runtime_stream_naws(Connection *c, Door *door, TerminalWindow before) {
    assert(before.rows == c->terminal.telnet.height);
    assert(door == (input == RUNTIME_STREAM_RETURN_TO_BBS ? NULL : &game));
    record('W');
}

void runtime_stream_discard_typeahead(Connection *c) {
    assert((c->door != NULL) == (c->app.connection.door != 0));
    record('D');
}

void terminal_set_binary(Terminal *t, int enabled) {
    assert(t && !enabled);
    record('E');
}

void session_scan_pause(Session *s) {
    assert(s->connection.door);
    record('A');
}

int session_notice(const Session *s, SessionNotice notice, unsigned n, uint64_t a, uint64_t b,
                   char *out, size_t capacity) {
    assert(s->connection.door && notice == SESSION_NOTICE_DOOR && !n && !a && !b);
    assert(out == result.text && capacity == sizeof(result.text));
    record('N');
    return notice_ok;
}

void session_abort(Session *s) {
    s->core.active = 0;
    record('!');
}

void session_door_finish(Session *s) {
    assert(!s->connection.door);
    record('F');
}

static void submit(void) {
    memset(&result, 0, sizeof(result));
    result.slot = 1;
    result.session = 71;
    result.service_next = 2;
    result.service_number = 26;
    runtime_door_result(&peers, &result, sample_time);
}

static void denied(void) {
    submit();
    expect("");
    assert(result.feedback.failed && result.feedback.door_error == DOOR_REQUEST_DENIED);
    assert(!strcmp(result.text, "ERR game unavailable\r\n"));
}

static void admission(Connection *c) {
    c->app.core.id = 70;
    c->app.core.user = 42;
    c->app.connection.binary_allowed = 1;
    denied();
    c->app.core.id = 71;
    c->app.core.user = 0;
    denied();
    c->app.core.user = 42;
    c->app.core.closing = 1;
    denied();
    c->app.core.closing = 0;
    c->app.connection.binary_allowed = 0;
    denied();
    c->app.connection.binary_allowed = 1;
    c->app.core.active = 1;
    c->app.core.user_epoch = 8;
    strcpy(c->app.core.username, "player");
    c->app.connection.columns = 90;
    c->app.connection.rows = 34;
    c->terminal.mode = TERMINAL_TELNET;
    select_frontend = 1;
    launch_error = DOOR_REQUEST_FULL;
    submit();
    expect("TS");
    assert(!c->door && !c->app.connection.door && result.feedback.failed);
    assert(!strcmp(result.text, "ERR game busy\r\n"));
    launch_error = DOOR_REQUEST_NONE;
}

static void returns(Connection *c) {
    notice_ok = 1;
    submit();
    expect("TSDAN");
    assert(c->door == &game && !result.feedback.failed);
    denied();
    c->io.pending.queued = sizeof(c->io.output) / 2 + 1;
    assert(runtime_door_advance(c, 701, 0));
    expect("BHW");
    c->io.pending.queued--;
    assert(runtime_door_advance(c, 701, 1));
    expect("BIWP");
    input = RUNTIME_STREAM_RETURN_TO_BBS;
    assert(runtime_door_advance(c, 701, 1));
    expect("BIWXDEF");
    assert(!c->door);

    select_frontend = 0;
    c->app.connection.legacy_connector = 1;
    submit();
    expect("TSDAN");
    input = RUNTIME_STREAM_CONTINUE;
    game.done = 1;
    assert(runtime_door_advance(c, 701, 1));
    expect("BIWPXDEF");
    assert(!c->door);
}

static void teardown(Connection *c) {
    c->app.connection.legacy_connector = 0;
    c->ssh = (LnSsh *)(void *)c;
    submit();
    expect("TSDAN");
    c->app.core.closing = 1;
    assert(!runtime_door_advance(c, 701, 1));
    expect("B");
    c->app.core.closing = 0;
    input = RUNTIME_STREAM_DISCONNECT;
    assert(!runtime_door_advance(c, 701, 1));
    expect("BI");
    runtime_door_stop(c);
    expect("X");
    assert(!c->door);
    c->ssh = NULL;
}

int main(void) {
    assert(runtime_peers_init(&peers, 2));
    result.structured = 1;
    result.slot = -1;
    result.service_next = 2;
    runtime_door_result(&peers, &result, sample_time);
    expect("L");
    assert(result.page.kind == OPERATION_PAGE_DOORS && result.page.data.doors.count == 1);
    assert(!strcmp(result.text, "GAMES\r\nGAME 26 60 Example\r\nEND GAMES\r\n"));
    result.service_number = 26;
    runtime_door_result(&peers, &result, sample_time);
    expect("");
    assert(!result.feedback.failed);
    denied();
    Connection *c = runtime_peers_attach(&peers, 1, 1);
    assert(c);
    admission(c);
    returns(c);
    teardown(c);
    /* Drop disposes the session before releasing the slot. */
    memset(&c->app, 0, sizeof(c->app));
    runtime_peers_release(&peers, c);

    c = runtime_peers_attach(&peers, 1, 2);
    assert(c);
    admission(c);
    notice_ok = 0;
    submit();
    expect("TSDAN!");
    assert(!c->app.core.active && c->door == &game);
    runtime_door_stop(c);
    expect("X");
    runtime_peers_release(&peers, c);
    runtime_peers_dispose(&peers);
    puts("PASS runtime Door: admission, output pressure, normal return, abort and teardown");
    return 0;
}
