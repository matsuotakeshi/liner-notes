/* Use real clock decisions and session snapshots. Simulate display and queue failures. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_deadlines.h"
#include "runtime_interactive.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static Connection peer;
static ConnectionPolicy policy;
static SessionNotice expected;
static unsigned renders, writes;
static int fail_render, fail_write, secret;

SessionUiSnapshot session_ui_snapshot(const Session *s) {
    assert(s == &peer.app);
    return (SessionUiSnapshot){.menu = 1, .secret = secret};
}

int ln_ssh_ready(const LnSsh *ssh) {
    assert(ssh);
    return 0;
}

int session_notice(const Session *s, SessionNotice notice, unsigned n, uint64_t a, uint64_t b,
                   char *message, size_t size) {
    assert(s == &peer.app && !s->core.closing && notice == expected);
    assert(!n && !a && !b && size >= sizeof("notice"));
    renders++;
    strcpy(message, "notice");
    return !fail_render;
}

int runtime_interactive_write(void *context, const char *data, size_t size) {
    assert(context == &peer && !peer.app.core.closing);
    assert(size == 6 && !memcmp(data, "notice", size));
    writes++;
    return !fail_write;
}

static void reset(void) {
    memset(&peer, 0, sizeof(peer));
    policy = (ConnectionPolicy){.idle_seconds = 20, .warning_seconds = 2, .grace_seconds = 3};
    policy.level_seconds[0] = 10;
    peer.clock.started = peer.clock.last_input = 1000;
    renders = writes = 0;
    fail_render = fail_write = secret = 0;
}

static void session_deadline(void) {
    reset();
    expected = SESSION_NOTICE_TIME_WARNING;
    assert(runtime_check_session_time(&peer, &policy, 8999));
    assert(peer.app.connection.session_limit_at == 11000 && !renders);
    assert(runtime_check_session_time(&peer, &policy, 9000));
    assert(runtime_check_session_time(&peer, &policy, 10999));
    assert(renders == 1 && writes == 1);
    expected = SESSION_NOTICE_TIME_GRACE;
    assert(runtime_check_session_time(&peer, &policy, 11000));
    assert(runtime_check_session_time(&peer, &policy, 13999));
    assert(!runtime_check_session_time(&peer, &policy, 14000));
    assert(renders == 2 && writes == 2);

    reset();
    secret = 1;
    assert(runtime_check_session_time(&peer, &policy, 9000));
    assert(!renders && peer.app.connection.session_limit_at == 11000);
    secret = 0;
    peer.app.connection.door = 1;
    assert(runtime_check_session_time(&peer, &policy, 11000));
    peer.app.connection.door = 0;
    peer.app.connection.zmodem = 1;
    assert(!runtime_check_session_time(&peer, &policy, 14000));
    assert(!renders && peer.clock.last_input == 1000);
}

static void activity_between_checks(void) {
    reset();
    policy.level_seconds[0] = 0;
    peer.app.core.pending = 1;
    assert(runtime_check_session_time(&peer, &policy, 21000));
    assert(peer.clock.last_input == 21000);
    peer.app.core.pending = 0;
    assert(runtime_check_idle_time(&peer, &policy, 21000));
    assert(runtime_check_session_time(&peer, &policy, 31000));
    peer.app.connection.binary = 1;
    assert(runtime_check_idle_time(&peer, &policy, 31000));
    assert(!renders);
    peer.app.connection.binary = 0;
    expected = SESSION_NOTICE_IDLE_WARNING;
    assert(runtime_check_idle_time(&peer, &policy, 31001));
    assert(renders == 1 && writes == 1);
    expected = SESSION_NOTICE_IDLE_CLOSED;
    assert(runtime_check_idle_time(&peer, &policy, 41000));
    assert(peer.app.core.closing && renders == 2 && writes == 2);
    assert(runtime_check_session_time(&peer, &policy, 41999));
    assert(!runtime_check_session_time(&peer, &policy, 42000));
}

static void failed_delivery(void) {
    for (int render = 0; render <= 1; ++render) {
        reset();
        expected = SESSION_NOTICE_TIME_WARNING;
        fail_render = render;
        fail_write = !render;
        peer.app.core.pending = 1;
        assert(!runtime_check_session_time(&peer, &policy, 9000));
        assert(renders == 1 && writes == (unsigned)!render);
        assert(peer.clock.last_input == 1000 && !peer.app.core.closing);

        reset();
        expected = SESSION_NOTICE_IDLE_CLOSED;
        fail_render = render;
        fail_write = !render;
        assert(!runtime_check_idle_time(&peer, &policy, 21000));
        assert(renders == 1 && writes == (unsigned)!render && !peer.app.core.closing);
    }
}

int main(void) {
    session_deadline();
    activity_between_checks();
    failed_delivery();
    puts("PASS: runtime time notices, activity snapshots, queue failures and final drain");
    return 0;
}
