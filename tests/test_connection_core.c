#include "connection_core.h"
#include "connection_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void output_pressure(void) {
    const size_t capacities[] = {1, 2, 3, 8192, SIZE_MAX};
    for (size_t i = 0; i < sizeof(capacities) / sizeof(capacities[0]); i++) {
        size_t capacity = capacities[i];
        size_t half = capacity / 2;
        assert(connection_output_ready(0, capacity));
        assert(!connection_output_ready(capacity, capacity));
        assert(!connection_output_ready(half + 1, capacity));
        assert(connection_output_ready(half, capacity));
    }
}

/* Try a rejected write before filling exactly the space freed by a short write.
 * The suffix and the erasure bound must survive rejection and an empty append. */
static void refill_output(ConnectionOutput queue, unsigned char *buffer, size_t capacity,
                          const unsigned char *data, size_t written) {
    const unsigned char extra[] = {11, 12, 13, 14, 15, 16, 17, 18, 19};
    unsigned char before[sizeof(extra)];
    assert(capacity < sizeof(extra));
    memcpy(before, buffer, capacity);
    size_t remaining = capacity - written;
    size_t head = queue.head;
    assert(!connection_output_append(&queue, buffer, capacity, extra, written + 1));
    assert(queue.head == head && queue.queued == remaining && queue.highwater == capacity);
    assert(!memcmp(buffer, before, capacity));
    assert(connection_output_append(&queue, buffer, capacity, extra, 0));
    assert(queue.head == head && queue.queued == remaining && queue.highwater == capacity);
    assert(!memcmp(buffer, before, capacity));

    assert(connection_output_append(&queue, buffer, capacity, extra, written));
    assert(!queue.head && queue.queued == capacity && queue.highwater == capacity);
    assert(!memcmp(buffer, data + written, remaining));
    assert(!memcmp(buffer + remaining, extra, written));
    assert(!connection_output_ready(queue.queued, capacity));
    assert(connection_output_consume(&queue, capacity));
    assert(!queue.head && !queue.queued && queue.highwater == capacity);
    assert(connection_output_ready(queue.queued, capacity));
}

/* SSH can resume input in the same turn as a short write. A blocked
 * write must leave the exact suffix ready for the next transport call. */
static void partial_output(void) {
    const unsigned char data[] = {255, 0, 3, 4, 5, 6, 7, 8};
    for (size_t written = 0; written <= sizeof(data); written++) {
        unsigned char buffer[sizeof(data)];
        ConnectionOutput queue = {0};
        assert(connection_output_append(&queue, buffer, sizeof(buffer), data, sizeof(data)));
        assert(connection_output_consume(&queue, written));
        assert(connection_output_consume(&queue, 0));
        assert(queue.queued == sizeof(data) - written);
        assert(queue.highwater == sizeof(data));
        assert(queue.head == (queue.queued ? written : 0));
        int ready = written >= sizeof(data) / 2;
        assert(connection_output_ready(queue.queued, sizeof(buffer)) == ready);
        if (queue.queued) {
            assert(!memcmp(buffer + queue.head, data + written, queue.queued));
        }
        refill_output(queue, buffer, sizeof(data), data, written);
    }
}

static void output_queue(void) {
    ConnectionOutput queue = {0};
    unsigned char bytes[8];
    const unsigned char data[] = {0, 255, 2, 3, 4, 5, 6, 7};
    assert(connection_output_append(&queue, bytes, sizeof(bytes), data, 6));
    assert(connection_output_consume(&queue, 4));
    assert(queue.head == 4 && queue.queued == 2 && queue.highwater == 6);
    assert(connection_output_append(&queue, bytes, sizeof(bytes), data, 2));
    assert(queue.head == 4 && queue.queued == 4 && queue.highwater == 8);
    assert(!connection_output_append(&queue, bytes, sizeof(bytes), data, SIZE_MAX));
    assert(!connection_output_consume(&queue, 5));
    assert(connection_output_consume(&queue, 0));
    assert(queue.head == 4 && queue.queued == 4);
    /* Only the next append needs to compact the unsent suffix. */
    assert(connection_output_append(&queue, bytes, sizeof(bytes), data + 2, 3));
    const unsigned char expected[] = {4, 5, 0, 255, 2, 3, 4};
    assert(!memcmp(bytes, expected, sizeof(expected)));
    assert(queue.head == 0 && queue.queued == 7 && queue.highwater == 8);
    assert(connection_output_consume(&queue, 7));
    assert(!queue.head && !queue.queued && queue.highwater == 8);
}

/* Output pressure pauses reads without exhausting the input buffer. */
static void read_budget(void) {
    const size_t used[] = {0, 511, 512, 513, 1023, 1024};
    const size_t expected[] = {512, 512, 512, 511, 1, 0};
    for (size_t i = 0; i < sizeof(used) / sizeof(used[0]); i++) {
        size_t window = connection_receive_window(used[i], 1024);
        ConnectionOutput queue = {.queued = 9, .highwater = 9};
        for (size_t sent = 0; sent <= 9; sent++) {
            size_t budget = connection_read_budget(window, queue.queued, 9);
            assert(budget == (sent >= 5 ? expected[i] : 0));
            ConnectionPollInput input = {
                .window = window, .queued = queue.queued, .output_capacity = 9};
            assert(connection_poll_plan(input).drop == (used[i] == 1024));
            if (queue.queued) {
                assert(connection_output_consume(&queue, 1));
            }
        }
    }
}

static void receive_pressure(void) {
    assert(connection_receive_window(0, 0) == 0);
    assert(connection_receive_window(1, 0) == 0);
    assert(connection_receive_window(0, SIZE_MAX) == 512);
    assert(connection_receive_window(511, 1024) == 512);
    assert(connection_receive_window(512, 1024) == 512);
    assert(connection_receive_window(513, 1024) == 511);
    assert(connection_receive_window(1023, 1024) == 1);
    assert(connection_receive_window(1024, 1024) == 0);

    /* Closing takes precedence once output drains, including held input. */
    for (unsigned flags = 0; flags < 16; ++flags) {
        int closing = flags & 1, held = flags & 2, transfer = flags & 4;
        size_t queued = flags & 8;
        int drained = closing && !queued;
        ConnectionPollInput input = {.window = 1,
                                     .queued = queued,
                                     .output_capacity = 8,
                                     .closing = closing,
                                     .ssh_input_held = held,
                                     .zmodem = transfer};
        assert(connection_poll_plan(input).drop == drained);
        input.window = 0;
        assert(connection_poll_plan(input).drop == (drained || (!held && !transfer)));
    }
}

/* Only a drained close or a full, unheld input buffer can force a drop.
 * Closing stops plain reads even while there is still output to flush. */
static void poll_transitions(void) {
    for (unsigned mask = 0; mask < 16; mask++) {
        int closing = mask & 1;
        int held = mask & 2;
        int transfer = mask & 4;
        size_t window = mask & 8;
        for (size_t queued = 0; queued <= 9; queued++) {
            int drop = (closing && !queued) || (!window && !held && !transfer);
            ConnectionPollInput input = {.window = window,
                                         .queued = queued,
                                         .output_capacity = 9,
                                         .closing = closing,
                                         .ssh_input_held = held,
                                         .zmodem = transfer};
            ConnectionPollPlan plan = connection_poll_plan(input);
            assert(plan.drop == drop);
            assert(plan.plain_read == (!drop && !closing && window && queued <= 4));
            assert(plan.plain_write == (!drop && queued));
        }
    }
}

static void poll_budget(void) {
    /* A poll covers every slot. Later slots must never lengthen the wait. */
    int wait = connection_poll_timeout(50, 0, 0, 117, 100);
    assert(wait == 17);
    assert(connection_poll_timeout(wait, 0, 0, 119, 100) == wait);
    assert(connection_poll_timeout(wait, 0, 0, 100, 100) == wait);
    assert(connection_poll_timeout(wait, 0, 0, 99, 100) == wait);
    assert(connection_poll_timeout(wait, 0, 0, UINT64_MAX, 100) == wait);
    assert(connection_poll_timeout(wait, 0, 0, UINT64_MAX, UINT64_MAX - 3) == 3);
    wait = connection_poll_timeout(wait, 1, 0, 0, 100);
    assert(wait == 1);
    assert(connection_poll_timeout(wait, 1, 1, 101, 100) == 0);
    assert(connection_poll_timeout(50, 0, 1, 0, 100) == 0);
    assert(connection_poll_timeout(0, 1, 0, 101, 100) == 0);
}

static void configure_limits(void) {
    ConnectionPolicy policy = {0};
    assert(connection_set_idle_limit(&policy, 86400));
    assert(connection_set_level_limit(&policy, 0, 45));
    assert(connection_set_level_limit(&policy, 5, 86400));
    assert(!connection_set_idle_limit(&policy, 86401));
    assert(!connection_set_idle_limit(&policy, UINT64_MAX));
    assert(!connection_set_level_limit(&policy, 5, 86401));
    assert(!connection_set_level_limit(&policy, 0, UINT64_MAX));
    assert(!connection_set_level_limit(&policy, 6, 0));
    assert(policy.idle_seconds == 86400);
    assert(policy.level_seconds[0] == 45 && policy.level_seconds[5] == 86400);
    assert(connection_set_idle_limit(&policy, 0));
    assert(connection_set_level_limit(&policy, 5, 0));
    assert(!policy.idle_seconds && !policy.level_seconds[5] && policy.level_seconds[0] == 45);
}

static void level_deadlines(void) {
    ConnectionPolicy policy = {.level_seconds = {1, 2, 3, 4, 5, 86400}};
    ConnectionClock clock = {.started = 300};
    ConnectionState state = {.user = 1};
    for (unsigned level = 0; level < 6; level++) {
        state.level = level;
        uint64_t seconds = level == 5 ? 86400 : level + 1;
        uint64_t deadline = clock.started + seconds * 1000;
        ConnectionTime result = connection_time_check(&policy, &clock, &state, deadline - 1);
        assert(result.limit_at == deadline && result.decision == CONNECTION_NONE);
        result = connection_time_check(&policy, &clock, &state, deadline);
        assert(result.limit_at == deadline && result.decision == CONNECTION_DROP);
    }
    state.level = 6;
    assert(connection_time_check(&policy, &clock, &state, 300).limit_at == 1300);
    state.level = 5;
    state.user = 0;
    assert(connection_time_check(&policy, &clock, &state, 300).limit_at == 1300);
}

static void time_limits(void) {
    ConnectionPolicy p = {
        .level_seconds = {3, 0, 10, 0, 0, 0}, .warning_seconds = 2, .grace_seconds = 1};
    ConnectionClock c = {.started = 1000};
    ConnectionState s = {.user = 1, .level = 2};
    assert(connection_time_check(&p, &c, &s, 8999).decision == CONNECTION_NONE);
    assert(connection_time_check(&p, &c, &s, 9000).decision == CONNECTION_WARNING);
    assert(connection_time_check(&p, &c, &s, 9500).decision == CONNECTION_NONE);
    assert(connection_time_check(&p, &c, &s, 11000).decision == CONNECTION_GRACE);
    assert(connection_time_check(&p, &c, &s, 11999).decision == CONNECTION_NONE);
    assert(connection_time_check(&p, &c, &s, 12000).decision == CONNECTION_DROP);
    s.admin = 1;
    assert(connection_time_check(&p, &c, &s, 999999).decision == CONNECTION_NONE);
    s.admin = 0;
    s.closing = 1;
    assert(connection_time_check(&p, &c, &s, 999999).decision == CONNECTION_NONE);
    s.closing = 0;
    s.level = 1;
    assert(connection_time_check(&p, &c, &s, 999999).decision == CONNECTION_NONE);
    s.user = 0;
    s.level = 5;
    assert(connection_time_check(&p, &c, &s, 5000).decision == CONNECTION_DROP);
    s.user = 1;
    s.level = 99;
    assert(connection_time_check(&p, &c, &s, 5000).decision == CONNECTION_DROP);
    s.level = 2;
    for (unsigned mode = 0; mode < 4; mode++) {
        ConnectionClock blocked = {.started = 1000};
        s.door = mode == 0;
        s.zmodem = mode == 1;
        s.binary = mode == 2;
        s.secret = mode == 3;
        assert(connection_time_check(&p, &blocked, &s, 9000).decision == CONNECTION_NONE);
        assert(connection_time_check(&p, &blocked, &s, 11000).decision == CONNECTION_NONE);
        assert(connection_time_check(&p, &blocked, &s, 12000).decision == CONNECTION_DROP);
        assert(!blocked.time_warning && !blocked.time_grace);
    }
    s = (ConnectionState){.user = 1, .level = 2, .pending = 1, .editing = 1};
    c = (ConnectionClock){.started = 1000};
    assert(connection_time_check(&p, &c, &s, 9000).decision == CONNECTION_WARNING);
    p.grace_seconds = 0;
    c = (ConnectionClock){.started = 1000};
    assert(connection_time_check(&p, &c, &s, 11000).decision == CONNECTION_DROP);
    p.grace_seconds = 1;
    c = (ConnectionClock){.started = 1000};
    s.secret = 1;
    assert(connection_time_check(&p, &c, &s, 500).decision ==
           CONNECTION_NONE); /* clock rollback clamps elapsed */
}
/* Transfer modes defer idle expiry and hide time warnings. A worker only
 * defers idle expiry. A Door or secret prompt only hides time warnings. */
static void overlap_deadlines(void) {
    ConnectionPolicy policy = {
        .idle_seconds = 5, .level_seconds = {0, 10}, .warning_seconds = 2, .grace_seconds = 1};
    for (unsigned mask = 0; mask < 32; mask++) {
        ConnectionState state = {.user = 1,
                                 .level = 1,
                                 .menu = 1,
                                 .binary = mask & 1,
                                 .zmodem = mask & 2,
                                 .pending = mask & 4,
                                 .door = mask & 8,
                                 .secret = mask & 16};
        ConnectionClock clock = {.started = 1000, .last_input = 1000};
        int active = state.binary || state.zmodem || state.pending;
        int quiet = state.binary || state.zmodem || state.door || state.secret;
        ConnectionTime check = connection_time_check(&policy, &clock, &state, 9000);
        assert(check.limit_at == 11000);
        assert(check.decision == (quiet ? CONNECTION_NONE : CONNECTION_WARNING));
        assert(clock.time_warning == !quiet);
        connection_busy_activity(&clock, &state, 9000);
        assert(clock.last_input == (active ? 9000u : 1000u));
        assert(connection_idle_check(&policy, &clock, &state, 9000) ==
               (active ? CONNECTION_NONE : CONNECTION_CLOSE));
        assert(connection_time_check(&policy, &clock, &state, 12000).decision == CONNECTION_DROP);
    }
}

static void session_deadline(void) {
    ConnectionPolicy p = {.level_seconds = {5, 0, 10}, .warning_seconds = 1, .grace_seconds = 2};
    ConnectionClock c = {.started = UINT64_C(4294967200)};
    ConnectionState s = {.level = 2};
    ConnectionTime result = connection_time_check(&p, &c, &s, c.started + 4000);
    assert(result.limit_at == c.started + 5000 && result.decision == CONNECTION_WARNING);
    s.user = 4;
    result = connection_time_check(&p, &c, &s, c.started + 7000);
    assert(result.limit_at == c.started + 10000 && result.decision == CONNECTION_NONE);
    result = connection_time_check(&p, &c, &s, c.started + 9000);
    assert(result.limit_at == c.started + 10000 && result.decision == CONNECTION_NONE);
    s.admin = 1;
    result = connection_time_check(&p, &c, &s, c.started + 12000);
    assert(result.limit_at == 0 && result.decision == CONNECTION_NONE);
    s.admin = 0;
    s.level = 1;
    result = connection_time_check(&p, &c, &s, c.started + 12000);
    assert(result.limit_at == 0 && result.decision == CONNECTION_NONE);
    s.level = 2;
    s.closing = 1;
    result = connection_time_check(&p, &c, &s, c.started + 12000);
    assert(result.limit_at == c.started + 10000 && result.decision == CONNECTION_NONE);
    s.closing = 0;
    result = connection_time_check(&p, &c, &s, c.started + 12000);
    assert(result.limit_at == c.started + 10000 && result.decision == CONNECTION_DROP);
    assert(c.time_warning && !c.time_grace);
}

static void idle_limits(void) {
    ConnectionPolicy p = {.idle_seconds = 10};
    ConnectionClock c = {.last_input = 1000};
    ConnectionState s = {.menu = 1};
    assert(connection_idle_check(&p, &c, &s, 5999) == CONNECTION_NONE);
    assert(connection_idle_check(&p, &c, &s, 6000) == CONNECTION_WARNING);
    assert(connection_idle_check(&p, &c, &s, 6500) == CONNECTION_NONE);
    connection_input(&c, 7000);
    assert(!c.idle_warned && c.last_input == 7000);
    assert(connection_idle_check(&p, &c, &s, 11999) == CONNECTION_NONE);
    assert(connection_idle_check(&p, &c, &s, 12000) == CONNECTION_WARNING);
    assert(connection_idle_check(&p, &c, &s, 17000) == CONNECTION_CLOSE);
    assert(c.idle_close == 18000 && !connection_idle_drained(&c, 17999) &&
           connection_idle_drained(&c, 18000));
    for (unsigned mode = 0; mode < 5; mode++) {
        c = (ConnectionClock){0};
        s = (ConnectionState){.admin = mode == 0,
                              .closing = mode == 1,
                              .pending = mode == 2,
                              .binary = mode == 3,
                              .zmodem = mode == 4};
        assert(connection_idle_check(&p, &c, &s, 999999) == CONNECTION_NONE);
        assert(!c.idle_close);
    }
    for (unsigned mode = 0; mode < 2; mode++) {
        c = (ConnectionClock){0};
        s = (ConnectionState){.menu = mode == 1, .secret = mode == 1};
        assert(connection_idle_check(&p, &c, &s, 5000) == CONNECTION_NONE);
        assert(!c.idle_warned && connection_idle_check(&p, &c, &s, 10000) == CONNECTION_CLOSE);
    }
    s = (ConnectionState){.menu = 1, .door = 1};
    c = (ConnectionClock){0};
    assert(connection_idle_check(&p, &c, &s, 10000) ==
           CONNECTION_CLOSE); /* Door is not idle exemption */
    for (unsigned seconds = 120; seconds <= 121; seconds++) {
        p.idle_seconds = seconds;
        c = (ConnectionClock){0};
        s = (ConnectionState){.menu = 1};
        uint64_t at = seconds == 120 ? 60000 : 61000;
        assert(connection_idle_check(&p, &c, &s, at - 1) == CONNECTION_NONE);
        assert(connection_idle_check(&p, &c, &s, at) == CONNECTION_WARNING);
    }
    p.idle_seconds = 0;
    assert(connection_idle_check(&p, &c, &s, 999999) == CONNECTION_NONE);
    for (unsigned mode = 0; mode < 3; mode++) {
        c = (ConnectionClock){.idle_warned = 1};
        s = (ConnectionState){.pending = mode == 0, .binary = mode == 1, .zmodem = mode == 2};
        connection_busy_activity(&c, &s, 12345);
        assert(c.last_input == 12345 && !c.idle_warned);
    }
    ConnectionClock other = {.last_input = 8};
    connection_input(&c, 555);
    assert(other.last_input == 8);
}

/* A request may begin or finish between the two idle checks in one poll pass.
 * A newly pending request suppresses expiry without resetting the clock yet. */
static void idle_transitions(void) {
    ConnectionPolicy policy = {.idle_seconds = 10};
    for (unsigned mask = 0; mask < 8; mask++) {
        ConnectionState busy = {.pending = mask & 1, .binary = mask & 2, .zmodem = mask & 4};
        ConnectionState quiet = {.door = 1, .secret = 1};
        ConnectionClock clock = {.last_input = 1000, .idle_warned = 1};
        ConnectionDecision expected = mask ? CONNECTION_NONE : CONNECTION_CLOSE;
        connection_busy_activity(&clock, &quiet, 11000);
        assert(clock.last_input == 1000 && clock.idle_warned);
        assert(connection_idle_check(&policy, &clock, &busy, 11000) == expected);
        assert(clock.last_input == 1000 && clock.idle_warned);

        clock = (ConnectionClock){.last_input = 1000, .idle_warned = 1};
        connection_busy_activity(&clock, &busy, 11000);
        assert(clock.last_input == (mask ? 11000 : 1000));
        assert(clock.idle_warned == !mask);
        assert(connection_idle_check(&policy, &clock, &quiet, 11000) == expected);
    }
}

/* A transfer can finish in the middle of a runtime pass. Busy activity delays
 * idle expiry, but never extends the member's total session allowance. */
static void transfer_drain(void) {
    ConnectionTransferDrain drain = {0};
    connection_transfer_end(&drain, 1000);
    assert(connection_transfer_step(&drain, 1499, 0) == TRANSFER_DRAIN_WAIT);
    assert(connection_transfer_step(&drain, 1500, 0) == TRANSFER_DRAIN_RESUME);
    assert(!drain.finished);

    connection_transfer_end(&drain, 2000);
    assert(connection_transfer_step(&drain, 2500, 1) == TRANSFER_DRAIN_WAIT);
    assert(connection_transfer_step(&drain, 2999, 0) == TRANSFER_DRAIN_WAIT);
    assert(connection_transfer_step(&drain, 3000, 0) == TRANSFER_DRAIN_RESUME);

    connection_transfer_end(&drain, 4000);
    assert(connection_transfer_step(&drain, 6000, 1) == TRANSFER_DRAIN_WAIT);
    assert(connection_transfer_step(&drain, 6001, 0) == TRANSFER_DRAIN_DROP);

    connection_transfer_end(&drain, 7000);
    assert(connection_transfer_step(&drain, 8501, 1) == TRANSFER_DRAIN_WAIT);
    assert(connection_transfer_step(&drain, 9001, 0) == TRANSFER_DRAIN_RESUME);
    assert(!drain.finished);

    /* Restarting after a failed helper must start both clocks afresh.
     * A final byte past the hard deadline must not resume command input. */
    connection_transfer_end(&drain, 10000);
    assert(drain.finished == 10000 && drain.quiet_since == 10000);
    assert(connection_transfer_step(&drain, 10499, 0) == TRANSFER_DRAIN_WAIT);
    assert(connection_transfer_step(&drain, 12001, 1) == TRANSFER_DRAIN_DROP);
    assert(drain.finished == 10000 && drain.quiet_since == 12001);
    connection_transfer_end(&drain, 13000);
    assert(connection_transfer_step(&drain, 13500, 0) == TRANSFER_DRAIN_RESUME);
    assert(!drain.finished);
}

static void transfer_to_menu(void) {
    ConnectionPolicy p = {.idle_seconds = 10, .level_seconds = {0, 20}, .grace_seconds = 1};
    for (unsigned mode = 0; mode < 3; mode++) {
        ConnectionState state = {
            .user = 1, .level = 1, .pending = mode == 0, .binary = mode == 1, .zmodem = mode == 2};
        ConnectionClock clock = {.started = 1000, .last_input = 1000};
        assert(connection_time_check(&p, &clock, &state, 16000).decision == CONNECTION_NONE);
        connection_busy_activity(&clock, &state, 16000);
        state = (ConnectionState){.user = 1, .level = 1, .menu = 1};
        assert(connection_idle_check(&p, &clock, &state, 16000) == CONNECTION_NONE);
        assert(connection_idle_check(&p, &clock, &state, 20999) == CONNECTION_NONE);
        assert(connection_time_check(&p, &clock, &state, 21000).decision == CONNECTION_GRACE);
        assert(connection_idle_check(&p, &clock, &state, 21000) == CONNECTION_WARNING);
        connection_input(&clock, 21500);
        assert(connection_time_check(&p, &clock, &state, 22000).decision == CONNECTION_DROP);
    }
    puts("PASS: worker and transfer completion refresh idle time without extending the session");
}

static void shutdowns(void) {
    ConnectionShutdown state = {0};
    assert(connection_shutdown_step(&state, 1000) == SHUTDOWN_WAIT);
    connection_shutdown_schedule(&state, 1000, 2, "maintenance");
    assert(state.at == 3000 && !state.drain);
    assert(connection_shutdown_remaining(&state, 1001) == 2 &&
           connection_shutdown_remaining(&state, 2999) == 1);
    assert(connection_shutdown_step(&state, 2999) == SHUTDOWN_WAIT);
    assert(connection_shutdown_step(&state, 3000) == SHUTDOWN_DRAIN);
    assert(state.drain == 3500 && connection_shutdown_remaining(&state, 3000) == 0);
    assert(connection_shutdown_step(&state, 3499) == SHUTDOWN_WAIT);
    assert(connection_shutdown_step(&state, 3500) == SHUTDOWN_STOP);
    connection_shutdown_cancel(&state);
    assert(!state.at && !state.drain && !*state.reason);
    assert(connection_shutdown_step(&state, 9999) == SHUTDOWN_WAIT);
    connection_shutdown_schedule(&state, 5000, 0, "now");
    assert(connection_shutdown_step(&state, 5000) == SHUTDOWN_DRAIN);
    connection_shutdown_schedule(&state, 5001, 10, "replaced");
    assert(state.at == 15001 && !state.drain);
    assert(!strcmp(state.reason, "replaced") &&
           connection_shutdown_step(&state, 6000) == SHUTDOWN_WAIT);
}

static void cleared_output(const char *buffer, size_t size) {
    for (size_t i = 0; i < size; i++) {
        assert(buffer[i] == 0);
    }
}

static void reports(void) {
    ConnectionState s = {.door = 1, .zmodem = 1, .binary = 1, .secret = 1, .chat = 1, .editing = 1};
    assert(connection_mode(&s) == CONNECTION_DOOR);
    s.door = 0;
    assert(connection_mode(&s) == CONNECTION_ZMODEM);
    s.zmodem = 0;
    assert(connection_mode(&s) == CONNECTION_BINARY);
    s.binary = 0;
    assert(connection_mode(&s) == CONNECTION_AUTH);
    s.secret = 0;
    assert(connection_mode(&s) == CONNECTION_CHAT);
    s.chat = 0;
    assert(connection_mode(&s) == CONNECTION_EDITOR);
    s.editing = 0;
    assert(connection_mode(&s) == CONNECTION_BBS);
    ConnectionSummary rows[2] = {
        {.id = 7,
         .mode = CONNECTION_DOOR,
         .telnet = 1,
         .login = "alice",
         .peer = "127.0.0.1:1234",
         .elapsed = 9,
         .idle = 2,
         .rx = 4294967296ULL,
         .tx = 8,
         .queued = 3,
         .columns = 80,
         .rows = 24},
        {.id = 8, .mode = CONNECTION_AUTH, .login = "guest", .columns = 100, .rows = 30}};
    char out[1024];
    assert(connection_protocol_list(rows, 2, out, sizeof(out)));
    assert(!strcmp(
        out,
        "CONNECTIONS\r\nCONNECTION 7 alice DOOR TELNET 127.0.0.1:1234 9 2 4294967296 8 3 80 24\r\nCONNECTION 8 guest AUTH RAW unknown 0 0 0 0 0 100 30\r\nEND CONNECTIONS\r\n"));
    size_t length = strlen(out);
    for (size_t size = 0; size <= length; size++) {
        char guarded[1026];
        memset(guarded, '!', sizeof(guarded));
        assert(!connection_protocol_list(rows, 2, guarded + 1, size));
        assert(guarded[0] == '!' && guarded[size + 1] == '!');
        cleared_output(guarded + 1, size);
    }
    assert(connection_protocol_list(rows, 2, out, length + 1));
    assert(connection_protocol_list(NULL, 0, out, sizeof(out)) &&
           !strcmp(out, "CONNECTIONS\r\nEND CONNECTIONS\r\n"));
    assert(!connection_protocol_list(rows, 2, NULL, sizeof(out)));
    rows[1].telnet = 2;
    assert(connection_protocol_list(rows, 2, out, sizeof(out)));
    assert(strstr(out, "CONNECTION 8 guest AUTH SSH unknown 0 0 0 0 0 100 30\r\n"));
    /* Even a late error must clear the first row and the remainder of the buffer. */
    rows[1].mode = (ConnectionMode)-1;
    memset(out, '!', sizeof(out));
    assert(!connection_protocol_list(rows, 2, out, sizeof(out)));
    cleared_output(out, sizeof(out));
    rows[0].mode = (ConnectionMode)99;
    assert(!connection_protocol_list(rows, 1, out, sizeof(out)) && !*out);
    assert(connection_elapsed(10, 20) == 0 && connection_elapsed(2000, 1000) == 1000);
}

static void streaming_report(void) {
    ConnectionSummary row = {.id = 1, .mode = CONNECTION_CHAT, .login = "guest"};
    char out[256];
    ConnectionReport report = connection_protocol_begin(out, sizeof(out));
    connection_protocol_append(&report, &row);
    row.mode = (ConnectionMode)99;
    connection_protocol_append(&report, &row);
    row.mode = CONNECTION_EDITOR;
    connection_protocol_append(&report, &row);
    assert(!connection_protocol_finish(&report));
    assert(!*out);

    report = connection_protocol_begin(out, sizeof(out));
    connection_protocol_append(&report, &row);
    row.id = 2;
    connection_protocol_append(&report, &row);
    assert(connection_protocol_finish(&report));
    assert(!strcmp(out, "CONNECTIONS\r\n"
                        "CONNECTION 1 guest EDITOR RAW unknown 0 0 0 0 0 0 0\r\n"
                        "CONNECTION 2 guest EDITOR RAW unknown 0 0 0 0 0 0 0\r\n"
                        "END CONNECTIONS\r\n"));
}

static void streaming_totals(void) {
    ConnectionSummary row = {.id = 3,
                             .mode = CONNECTION_BBS,
                             .login = "reader",
                             .elapsed = UINT64_C(4294967300),
                             .idle = UINT64_C(4294967299),
                             .rx = UINT64_C(4294967298),
                             .tx = UINT64_C(4294967297)};
    const char expected[] = "CONNECTIONS\r\n"
                            "CONNECTION 3 reader BBS RAW unknown "
                            "4294967300 4294967299 4294967298 4294967297 0 0 0\r\n"
                            "END CONNECTIONS\r\n";
    char out[sizeof(expected)];
    ConnectionReport report = connection_protocol_begin(out, sizeof(out));
    connection_protocol_append(&report, &row);
    assert(connection_protocol_finish(&report));
    assert(report.used == sizeof(expected) - 1);
    assert(!memcmp(out, expected, sizeof(expected)));

    /* One byte short: discard even the complete row preceding the footer. */
    out[sizeof(out) - 1] = '!';
    report = connection_protocol_begin(out, sizeof(out) - 1);
    connection_protocol_append(&report, &row);
    assert(report.out && report.used > 0);
    assert(!connection_protocol_finish(&report));
    assert(!report.out && !report.used && !report.capacity);
    cleared_output(out, sizeof(out) - 1);
    assert(out[sizeof(out) - 1] == '!');
}

static void control_replies(void) {
    static const struct {
        ConnectionReply reply;
        uint32_t number;
        const char *text;
    } cases[] = {
        {CONNECTION_ANNOUNCED, 1, "ANNOUNCE SENT\r\n"},
        {CONNECTION_DISCONNECTED, UINT32_MAX, "DISCONNECTED 4294967295\r\n"},
        {CONNECTION_MISSING, 9, "ERR no connection\r\n"},
        {CONNECTION_CANCELLED, 19, "SHUTDOWN CANCELLED\r\n"},
        {CONNECTION_SCHEDULED, 0, "SHUTDOWN SCHEDULED 0\r\n"},
        {CONNECTION_SCHEDULED, 30, "SHUTDOWN SCHEDULED 30\r\n"},
    };
    char out[64];
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        const size_t length = strlen(cases[i].text);
        for (size_t size = 0; size <= length + 1; size++) {
            memset(out, '!', sizeof(out));
            int ok = connection_protocol_reply(cases[i].reply, cases[i].number, out, size);
            assert(ok == (size > length));
            assert(out[size] == '!');
            if (ok) {
                assert(!strcmp(out, cases[i].text));
            } else {
                cleared_output(out, size);
            }
        }
    }
    assert(!connection_protocol_reply((ConnectionReply)99, 0, out, sizeof(out)) && !*out);
    assert(!connection_protocol_reply(CONNECTION_ANNOUNCED, 0, NULL, sizeof(out)));
}

int main(void) {
    output_pressure();
    output_queue();
    partial_output();
    read_budget();
    receive_pressure();
    poll_transitions();
    poll_budget();
    configure_limits();
    level_deadlines();
    time_limits();
    overlap_deadlines();
    session_deadline();
    idle_limits();
    idle_transitions();
    transfer_drain();
    transfer_to_menu();
    shutdowns();
    reports();
    streaming_report();
    streaming_totals();
    control_replies();
    puts(
        "PASS connection core: deadlines, exemptions, notices, input activity, shutdown/cancel, legacy report and bounds");
    return 0;
}
