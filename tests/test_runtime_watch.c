/* Exercise the single-session decision with real poll registration and timeout
 * calculation. No descriptors in this test are used for native I/O. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_watch.h"
#include "runtime_channel.h"
#include "runtime_deadlines.h"
#include "runtime_door.h"
#include "runtime_interactive.h"
#include "runtime_queue.h"
#include "runtime_records.h"
#include "runtime_zmodem.h"
#include "zmodem_host.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static Connection peer;
static ConnectionCursor position = {.slot = 4, .current = &peer};
static ConnectionPolicy limits;
static RuntimeTransferLauncher transfers;
static RuntimePoll batch;
static RuntimeChannelStep channel;
static char events[32], fail_at;
static size_t used;
static int buffered, transition;

/* B/A journal before/after, T/L session/idle deadlines, C channel,
 * D/Z/I application, P poll plan, W helper wakeup, F buffered input,
 * S socket interests. A failed step must not run later phases. */
static int mark(char event) {
    assert(used + 1 < sizeof(events));
    events[used++] = event;
    events[used] = 0;
    return fail_at != event;
}

int runtime_records_update(const SessionCore *core, uint64_t now, RuntimeRecordPhase phase) {
    assert(core == &position.current->app.core && core->slot == position.slot && now == 800);
    if (phase == RUNTIME_RECORDS_BEFORE) {
        assert(!peer.app.core.user);
        return mark('B');
    }
    assert(phase == RUNTIME_RECORDS_AFTER);
    assert(peer.app.core.user == (channel == RUNTIME_CHANNEL_WAIT ? 0u : 9u));
    return mark('A');
}

int runtime_check_session_time(Connection *c, const ConnectionPolicy *policy, uint64_t now) {
    assert(c == &peer && policy == &limits && now == 800);
    return mark('T');
}

RuntimeChannelStep runtime_channel_prepare(Connection *c, uint64_t now, int *timeout) {
    assert(c == &peer && now == 800 && timeout == &batch.timeout_ms);
    mark('C');
    if (channel == RUNTIME_CHANNEL_HELD) {
        *timeout = 0;
    }
    return channel;
}

static int application(Connection *c, uint64_t now, int input, char event) {
    assert(c == &peer && now == 800 && input == (channel == RUNTIME_CHANNEL_READY));
    c->app.core.user = 9;
    if (transition) {
        c->app.connection.zmodem = !c->app.connection.zmodem;
    }
    return mark(event);
}

int runtime_door_advance(Connection *c, uint64_t now, int input) {
    return application(c, now, input, 'D');
}

RuntimeZmodemRoute runtime_queue_route(const Session *s, int generation, const char *line) {
    (void)s;
    (void)generation;
    (void)line;
    assert(0 && "only forward the callback");
    return RUNTIME_ZMODEM_REJECTED;
}

int runtime_zmodem_advance(Connection *c, uint64_t now, int input,
                           RuntimeTransferLauncher *launcher, RuntimeZmodemRequest route) {
    assert(launcher == &transfers && route == runtime_queue_route);
    return application(c, now, input, 'Z');
}

int runtime_interactive_advance(Connection *c, uint64_t now, int input) {
    return application(c, now, input, 'I');
}

int runtime_check_idle_time(Connection *c, const ConnectionPolicy *policy, uint64_t now) {
    assert(c == &peer && policy == &limits && now == 800);
    return mark('L');
}

ConnectionPollPlan runtime_io_poll_plan(const RuntimeIo *io, int closing, int held, int zmodem) {
    assert(io == &peer.io && closing == peer.app.core.closing && held == peer.ssh_input_held);
    assert(zmodem == peer.app.connection.zmodem);
    return (ConnectionPollPlan){.drop = !mark('P'), .plain_write = 1};
}

int zhost_control_fd(const ZHost *host) {
    assert(host == peer.transfer.host && peer.app.connection.zmodem);
    mark('W');
    return 13;
}

int runtime_interactive_buffered(const Connection *c) {
    assert(c == &peer);
    mark('F');
    return buffered;
}

short runtime_channel_interests(const Connection *c, ConnectionPollPlan plan) {
    assert(c == &peer && plan.plain_write && !plan.plain_read);
    mark('S');
    return POLLOUT;
}

static void reset_pass(void) {
    assert(runtime_poll_begin(&batch, 11));
    peer.fd = 12;
    peer.app.core.slot = position.slot;
    peer.app.core.user = 0;
    peer.app.core.wake = 808;
    peer.app.connection.door = 0;
    peer.app.connection.zmodem = 0;
    peer.ssh_input_held = 1;
    channel = RUNTIME_CHANNEL_READY;
    fail_at = 0;
    buffered = transition = 0;
    used = 0;
}

static void check(RuntimeWatch expected, const char *order, int timeout) {
    unsigned initial = batch.count;
    assert(runtime_watch_session(&batch, &position, 800, &limits, &transfers) == expected);
    assert(!strcmp(events, order) && batch.timeout_ms == timeout);
    assert(peer.fd == 12 && position.current == &peer && position.slot == 4);
    assert(batch.fds[0].fd == 11 && batch.slots[0] == RUNTIME_POLL_LISTENER);
    if (strchr(order, 'W') && initial < RUNTIME_POLL_CAPACITY) {
        assert(batch.slots[initial] == RUNTIME_POLL_WAKE && batch.fds[initial].fd == 13);
        initial++;
    }
    if (expected == RUNTIME_WATCH_READY) {
        assert(batch.slots[initial] == 4 && batch.fds[initial].fd == 12);
        assert(batch.fds[initial].events == POLLOUT);
        initial++;
    }
    assert(batch.count == initial);
}

/* A previous socket requested an immediate poll. Later peers must still
 * advance and register their descriptors, even if registration runs short. */
static void immediate_poll(void) {
    reset_pass();
    assert(runtime_poll_watch(&batch, 10, POLLIN, 1));
    batch.timeout_ms = 0;
    check(RUNTIME_WATCH_READY, "BTCILAPFS", 0);
    assert(batch.slots[1] == 1 && batch.fds[1].fd == 10 && batch.fds[1].events == POLLIN);

    reset_pass();
    batch.timeout_ms = 0;
    peer.app.connection.zmodem = 1;
    batch.count = RUNTIME_POLL_CAPACITY - 1;
    check(RUNTIME_WATCH_FAILED, "BTCZLAPWFS", 0);

    reset_pass();
    peer.app.connection.door = 1;
    peer.app.connection.zmodem = 1;
    buffered = 1;
    check(RUNTIME_WATCH_READY, "BTCDLAPWFS", 0);
}

int main(void) {
    immediate_poll();
    reset_pass();
    check(RUNTIME_WATCH_READY, "BTCILAPFS", 8);
    reset_pass();
    batch.timeout_ms = 3;
    check(RUNTIME_WATCH_READY, "BTCILAPFS", 3);
    reset_pass();
    channel = RUNTIME_CHANNEL_WAIT;
    check(RUNTIME_WATCH_READY, "BTCLAPFS", 8);
    reset_pass();
    channel = RUNTIME_CHANNEL_HELD;
    peer.app.connection.door = 1;
    peer.app.connection.zmodem = 1;
    check(RUNTIME_WATCH_READY, "BTCDLAPWFS", 0);
    reset_pass();
    transition = 1;
    check(RUNTIME_WATCH_READY, "BTCILAPWFS", 1);
    reset_pass();
    transition = buffered = 1;
    peer.app.connection.zmodem = 1;
    check(RUNTIME_WATCH_READY, "BTCZLAPFS", 0);
    reset_pass();
    peer.app.connection.zmodem = 1;
    fail_at = 'Z';
    check(RUNTIME_WATCH_DROP, "BTCZ", 50);
    reset_pass();
    peer.app.connection.door = 1;
    fail_at = 'D';
    check(RUNTIME_WATCH_DROP, "BTCD", 50);
    reset_pass();
    channel = RUNTIME_CHANNEL_CLOSED;
    check(RUNTIME_WATCH_DROP, "BTC", 50);

    static const char *const failures[] = {"B", "BT", "BTCI", "BTCIL", "BTCILA", "BTCILAP"};
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
        reset_pass();
        fail_at = failures[i][strlen(failures[i]) - 1];
        int journal = fail_at == 'B' || fail_at == 'A';
        check(journal ? RUNTIME_WATCH_FAILED : RUNTIME_WATCH_DROP, failures[i], 50);
    }
    reset_pass();
    peer.app.connection.zmodem = 1;
    batch.count = RUNTIME_POLL_CAPACITY;
    check(RUNTIME_WATCH_FAILED, "BTCZLAPW", 50);
    reset_pass();
    peer.app.connection.zmodem = 1;
    batch.count = RUNTIME_POLL_CAPACITY - 1;
    check(RUNTIME_WATCH_FAILED, "BTCZLAPWFS", 1);
    puts("PASS: session phases, mode transitions, deadlines and partial poll registration");
    return 0;
}
