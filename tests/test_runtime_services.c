/* Real slots, shutdown timer and RAW formatting. Record the callbacks that
 * would otherwise publish data to sessions or start a Door. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_services.h"
#include "runtime_door.h"
#include "runtime_report.h"
#include "runtime_userlog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static RuntimePeers peers;
static ConnectionShutdown shutdown_state;
static BoardResult result;
static unsigned samples;
static char trace[64];
static size_t used;

static void record(char event, int slot) {
    assert(used + 2 < sizeof(trace));
    trace[used++] = event;
    trace[used++] = (char)('0' + slot);
    trace[used] = 0;
}

static uint64_t now_ms(void) {
    samples++;
    return 1234;
}

static void drop(Connection *target) {
    record('D', target->app.core.slot);
    runtime_peers_release(&peers, target);
}

void session_revoke(Session *session) {
    record('R', session->core.slot);
}

void session_access_refresh(Session *session) {
    record('A', session->core.slot);
}

void session_board_refresh(Session *session) {
    record('B', session->core.slot);
}

void session_notify(Session *session, MessageId id, uint32_t number, const char *body) {
    if (id == MSG_SHUTDOWN_NOTICE) {
        assert(number == 20 && shutdown_state.at == 21234 && !strcmp(body, "window"));
    } else if (id == MSG_SHUTDOWN_STOPPING) {
        assert(!number && !*body);
        record('S', session->core.slot);
        return;
    } else if (id == MSG_SHUTDOWN_CANCELLED) {
        assert(!number && !shutdown_state.at && !*body);
    } else {
        assert(id == MSG_ADMIN_NOTICE && !number && !strcmp(body, "window"));
    }
    record('N', session->core.slot);
}

void runtime_door_result(const RuntimePeers *table, BoardResult *r, uint64_t (*clock_ms)(void)) {
    assert(table == &peers && r == &result && clock_ms == now_ms);
    record('J', r->slot);
}

void runtime_report_connections(const RuntimePeers *table, BoardResult *r,
                                uint64_t (*clock_ms)(void)) {
    assert(table == &peers && r == &result && clock_ms == now_ms);
    record('L', r->slot);
}

void runtime_userlog_result(BoardResult *r, uint64_t now) {
    assert(r == &result && now == 1234);
    record('H', r->slot);
}

static void attach(int slot, unsigned long id) {
    Connection *c = runtime_peers_attach(&peers, slot, (RuntimeSocket)(slot + 3));
    assert(c);
    c->app.core.slot = slot;
    c->app.core.id = id;
    c->app.core.user = 5;
}

static void begin(int action) {
    memset(&result, 0, sizeof(result));
    result.service_action = action;
    result.slot = 2;
    result.session = 12;
    result.service_number = 20;
    strcpy(result.service_text, "window");
    strcpy(result.text, "worker");
    samples = 0;
    trace[0] = 0;
    used = 0;
}

static void apply(const char *events, const char *text, unsigned clocks) {
    RuntimeServices services = {
        .peers = &peers, .shutdown = &shutdown_state, .now_ms = now_ms, .drop = drop};
    runtime_services_apply(&services, &result);
    assert(!strcmp(events, trace));
    assert(!strcmp(text, result.text));
    assert(samples == clocks);
}

static void priorities(void) {
    begin('J');
    result.all_accounts_changed = 1;
    result.access_refresh = 1;
    result.board_refresh = 1;
    apply("J2", "worker", 0);

    const char history[] = "uUV";
    for (size_t i = 0; history[i]; i++) {
        begin(history[i]);
        result.all_accounts_changed = 1;
        result.access_refresh = 1;
        result.board_refresh = 1;
        apply("R0R3A0A2A3H2", "worker", 1);
    }
    begin('L');
    result.access_refresh = 1;
    result.board_refresh = 1;
    apply("A0A2A3B0B2B3", "worker", 0);
    begin('L');
    apply("L2", "worker", 0);
    begin('b');
    result.session = 999;
    result.all_accounts_changed = 1;
    apply("R0R2R3B0B2B3", "worker", 0);
    begin('K');
    result.board_refresh = 1;
    apply("B0B2B3", "worker", 0);
    assert(peers.occupied == 3);
}

static void controls(void) {
    begin('A');
    apply("N0N2N3", "ANNOUNCE SENT\r\n", 0);
    assert(!result.feedback.failed && !result.feedback.connection_control);
    begin('S');
    apply("N0N2N3", "SHUTDOWN SCHEDULED 20\r\n", 1);
    assert(!result.feedback.failed && result.feedback.connection_control);
    begin('C');
    apply("N0N2N3", "SHUTDOWN CANCELLED\r\n", 0);
    assert(!result.feedback.failed && result.feedback.connection_control);
    begin('K');
    apply("D3", "DISCONNECTED 20\r\n", 0);
    assert(peers.occupied == 2 && result.feedback.connection_control);
    attach(3, 21);
    begin('K');
    apply("", "ERR no connection\r\n", 0);
    assert(peers.occupied == 3 && result.feedback.failed && !result.feedback.connection_control);

    const int unrelated[] = {0, 'G', 'g', 'M', '8', 256 + 'S'};
    for (size_t i = 0; i < sizeof(unrelated) / sizeof(unrelated[0]); i++) {
        begin(unrelated[i]);
        apply("", "worker", 0);
        assert(!result.feedback.failed && !result.feedback.connection_control);
    }
}

void session_tick(Session *session, uint64_t now) {
    assert(now == 4321 && !session->core.closing && !session_transfer_active(session));
    record('T', session->core.slot);
}

static void drain(void) {
    RuntimeServices services = {
        .peers = &peers, .shutdown = &shutdown_state, .now_ms = now_ms, .drop = drop};
    begin(0);
    Connection *first = runtime_peers_at(&peers, 0);
    Connection *last = runtime_peers_at(&peers, 3);
    first->app.connection.door = 1;
    runtime_peers_at(&peers, 2)->app.connection.binary = 1;
    last->app.connection.zmodem = 1;
    runtime_services_drain(&services, 4321);
    assert(!strcmp(trace, "S0S2S3T0D2D3"));
    assert(!samples && first->app.core.closing && peers.occupied == 1 && peers.scan_end == 1);

    /* A pending transfer still accepts text. Even after a drop in an earlier
     * slot, it must see the same tick before being marked closing. */
    begin(0);
    runtime_peers_release(&peers, first);
    attach(0, 22);
    attach(3, 23);
    first->app.connection.door = 0;
    first->app.core.closing = 0;
    first->app.connection.zmodem = 1;
    last->app.connection.zmodem = 0;
    last->app.connection.zmodem_start = 1;
    runtime_services_drain(&services, 4321);
    assert(!strcmp(trace, "S0S3D0T3"));
    assert(!samples && last->app.core.closing && peers.occupied == 1);
}

int main(void) {
    assert(runtime_peers_init(&peers, 4));
    attach(0, 10);
    attach(2, 12);
    attach(3, 20);
    priorities();
    controls();
    drain();
    ConnectionCursor cursor = {0};
    while (runtime_peers_next(&peers, &cursor)) {
        runtime_peers_release(&peers, cursor.current);
    }
    runtime_peers_dispose(&peers);
    puts("PASS runtime services: refresh order, history, control notices and slot reuse");
    return 0;
}
