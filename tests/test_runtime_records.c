/* Exercise the lifetime of the slot journal without starting a worker. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_records.h"
#include "board.h"
#include "userlog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static Connection peer;
static char events[32];
static unsigned length;
static uint64_t ticks;
static int expected_slot;
static int save, fail_prepare, refuse, fail_update, fail_close, fail_open, fail_maintenance;

static void record(char event) {
    assert(length < sizeof(events) - 1);
    events[length++] = event;
    events[length] = '\0';
}

static void expect(const char *order) {
    assert(!strcmp(events, order));
    length = 0;
    events[0] = '\0';
}

static uint64_t clock_ms(void) {
    return ++ticks;
}

int userlog_connect(int slot, const char *transport, uint64_t now) {
    assert(slot == expected_slot && now == 10 && !peer.userlog_registered);
    assert(!strcmp(transport, peer.terminal.mode == TERMINAL_TELNET ? "TELNET" : "RAW"));
    record('C');
    return !fail_open;
}

int userlog_update(int slot, uint32_t user, uint64_t now) {
    assert(slot == expected_slot && user == peer.app.core.user && now == ticks);
    record(user ? 'U' : 'G');
    return !fail_update;
}

int userlog_maintain(void) {
    record('M');
    return !fail_maintenance;
}

int userlog_disconnect(int slot, uint64_t now) {
    assert(slot == expected_slot && now == ticks && now == 22);
    record('D');
    return !fail_close;
}

void board_conference_session(int slot, unsigned long id, uint32_t user, uint32_t epoch) {
    assert(slot == expected_slot && !id && !user && !epoch);
    record('B');
}

int session_disconnect_preferences(const Session *session, BoardRequest *request) {
    assert(session == &peer.app);
    record(request ? 'P' : '?');
    if (request) {
        assert(save && !request->user);
        request->user = session->core.user;
        if (fail_prepare) {
            return 0;
        }
    }
    return save;
}

int board_save_disconnect(const BoardRequest *request) {
    assert(request->user == 9);
    record('Q');
    return !refuse;
}

static void reset(void) {
    memset(&peer, 0, sizeof(peer));
    peer.app.core.slot = expected_slot;
    ticks = 20;
    save = fail_prepare = refuse = fail_open = fail_update = fail_close = fail_maintenance = 0;
}

static void partial_start(void) {
    reset();
    assert(runtime_records_finish(&peer, clock_ms) == RUNTIME_RECORDS_OK);
    expect("?");
    peer.app.core.id = 8;
    fail_open = 1;
    assert(!runtime_records_start(&peer, 10));
    assert(!peer.userlog_registered);
    assert(runtime_records_finish(&peer, clock_ms) == RUNTIME_RECORDS_OK);
    expect("CB?");
    assert(ticks == 20);
}

static void active_session(void) {
    reset();
    peer.app.core.id = 8;
    peer.terminal.mode = TERMINAL_TELNET;
    assert(runtime_records_start(&peer, 10));
    assert(peer.userlog_registered);
    assert(runtime_records_update(&peer.app.core, ticks, RUNTIME_RECORDS_BEFORE));
    peer.app.core.user = 9;
    assert(runtime_records_update(&peer.app.core, ticks, RUNTIME_RECORDS_AFTER));
    expect("CGMU");
    fail_maintenance = 1;
    assert(!runtime_records_update(&peer.app.core, ticks, RUNTIME_RECORDS_BEFORE));
    expect("UM");
    fail_update = 1;
    assert(!runtime_records_update(&peer.app.core, ticks, RUNTIME_RECORDS_BEFORE));
    assert(!runtime_records_update(&peer.app.core, ticks, RUNTIME_RECORDS_AFTER));
    expect("UU");
}

static void preferences_without_journal(void) {
    for (int blocked = 0; blocked <= 1; ++blocked) {
        reset();
        peer.app.core.id = 8;
        peer.app.core.user = 9;
        save = 1;
        refuse = blocked;
        RuntimeRecordResult result = runtime_records_finish(&peer, clock_ms);
        expect("B?PQ");
        assert(ticks == 20);
        assert(result == (blocked ? RUNTIME_PREFERENCES_FAILED : RUNTIME_RECORDS_OK));
    }
}

/* A positive eligibility probe does not guarantee a complete request. */
static void incomplete_preferences(void) {
    for (unsigned i = 0; i < 4; ++i) {
        reset();
        peer.app.core.id = 8;
        peer.app.core.user = 9;
        save = fail_prepare = 1;
        fail_update = i == 2;
        fail_close = i == 3;
        if (i) {
            assert(runtime_records_start(&peer, 10));
        }
        RuntimeRecordResult result = runtime_records_finish(&peer, clock_ms);
        expect(!i ? "B?P" : fail_update ? "CB?PU" : "CB?PUD");
        assert(result == (i < 2 ? RUNTIME_PREFERENCES_FAILED : RUNTIME_JOURNAL_FAILED));
    }
}

static void disconnect(void) {
    for (unsigned i = 0; i < 16; ++i) {
        reset();
        peer.app.core.id = 8;
        peer.app.core.user = 9;
        save = i & 8;
        refuse = i & 1;
        fail_update = i & 2;
        fail_close = i & 4;
        assert(runtime_records_start(&peer, 10));
        RuntimeRecordResult result = runtime_records_finish(&peer, clock_ms);
        if (save) {
            expect(fail_update ? "CB?PQU" : "CB?PQUD");
        } else {
            expect(fail_update ? "CB?U" : "CB?UD");
        }
        assert(ticks == (fail_update ? 21u : 22u));
        if (fail_update || fail_close) {
            assert(result == RUNTIME_JOURNAL_FAILED);
        } else {
            assert(result == (save && refuse ? RUNTIME_PREFERENCES_FAILED : RUNTIME_RECORDS_OK));
        }
    }
}

int main(void) {
    expected_slot = 3;
    partial_start();
    active_session();
    preferences_without_journal();
    incomplete_preferences();
    disconnect();
    /* Slot zero is valid, including the transition from guest to member. */
    expected_slot = 0;
    active_session();
    reset();
    peer.app.core.id = 12;
    assert(runtime_records_start(&peer, 10));
    assert(runtime_records_finish(&peer, clock_ms) == RUNTIME_RECORDS_OK);
    expect("CB?GD");
    puts("PASS: slot journal registration, identity transitions and disconnect failures");
    return 0;
}
