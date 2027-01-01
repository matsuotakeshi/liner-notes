/* Compare both representations of one authorized snapshot with holes in the table. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_report.h"
#include "connection_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static BoardResult result;
static char expected[BOARD_REPLY];
static unsigned ticks;
static int ready;
static const Session *secret_input;

static uint64_t sample_time(void) {
    return 10999 + (ticks++ % 2);
}

SessionUiSnapshot session_ui_snapshot(const Session *session) {
    return (SessionUiSnapshot){
        .menu = 1, .editing = session->core.id == 17, .secret = session == secret_input};
}

int ln_ssh_ready(const LnSsh *ssh) {
    assert(ssh);
    return ready;
}

static void compare_reports(const RuntimePeers *peers, size_t count) {
    ticks = 0;
    strcpy(result.text, "untouched");
    result.structured = 1;
    runtime_report_connections(peers, &result, sample_time);
    assert(!result.feedback.failed && !strcmp(result.text, "untouched"));
    assert(result.page.kind == OPERATION_PAGE_CONNECTIONS);
    assert(result.page.data.connections.count == count && ticks == 2 * count);
    assert(connection_protocol_list(result.page.data.connections.rows, count, expected,
                                    sizeof(expected)));

    /* Even a populated structured page belongs to the caller of the RAW path. */
    result.page.data.connections.count = 99;
    result.page.data.connections.rows[0].id = 1000;
    result.structured = 0;
    runtime_report_connections(peers, &result, sample_time);
    assert(result.page.data.connections.count == 99);
    assert(result.page.data.connections.rows[0].id == 1000);
    assert(!result.feedback.failed && !strcmp(result.text, expected) && ticks == 4 * count);
}

/* The loop samples transfer activity before the helper can return to the menu. */
static void transfer_deadline(Connection *c) {
    ConnectionPolicy policy = {.idle_seconds = 3, .level_seconds = {10}};
    ConnectionClock clock = {.started = 1000, .last_input = 1000, .idle_warned = 1};
    c->app.connection.zmodem = 1;
    ConnectionState busy = runtime_connection_state(c);
    assert(busy.zmodem && !busy.binary && !busy.pending);
    connection_busy_activity(&clock, &busy, 9000);
    assert(clock.last_input == 9000 && !clock.idle_warned);
    c->app.connection.zmodem = 0;
    ConnectionState after = runtime_connection_state(c);
    assert(!after.zmodem && after.menu);
    assert(connection_idle_check(&policy, &clock, &after, 9000) == CONNECTION_NONE);
    assert(connection_time_check(&policy, &clock, &after, 11000).decision == CONNECTION_DROP);
}

/* A ready transport can still have a secret prompt. Check the two paths
 * independently so a prompt on one line cannot change the other line. */
static void secret_prompts(const RuntimePeers *peers, const Connection *guest,
                           const Connection *ssh) {
    secret_input = &guest->app;
    compare_reports(peers, 3);
    assert(strstr(result.text, "CONNECTION 8 guest AUTH TELNET "));
    assert(strstr(result.text, "CONNECTION 3 guest BBS SSH "));

    secret_input = &ssh->app;
    compare_reports(peers, 3);
    assert(strstr(result.text, "CONNECTION 8 guest BBS TELNET "));
    assert(strstr(result.text, "CONNECTION 3 guest AUTH SSH "));
    secret_input = NULL;
}

int main(void) {
    RuntimePeers peers = {0};
    assert(runtime_peers_init(&peers, 5));
    compare_reports(&peers, 0);
    Connection *ssh = runtime_peers_attach(&peers, 4, 4);
    Connection *member = runtime_peers_attach(&peers, 0, 0);
    Connection *guest = runtime_peers_attach(&peers, 2, 2);
    assert(ssh && member && guest);
    ssh->ssh = (LnSsh *)(void *)ssh; /* Non-null transport token, never dereferenced. */
    ssh->app.core.id = 3;
    member->app.core.id = 17;
    member->app.core.user = 42;
    strcpy(member->app.core.username, "reader");
    strcpy(member->peer, "127.0.0.1:4321");
    member->clock.started = 1000;
    member->clock.last_input = 9000;
    member->io.rx_bytes = UINT64_C(4294967297);
    member->io.tx_bytes = 456;
    member->io.pending.queued = 123;
    member->app.connection.columns = 80;
    member->app.connection.rows = 24;
    guest->terminal.mode = TERMINAL_TELNET;
    guest->app.core.id = 8;
    transfer_deadline(guest);
    guest->clock.started = guest->clock.last_input = 12000;
    strcpy(guest->app.core.username, "not-logged-in");

    compare_reports(&peers, 3);
    assert(!strcmp(result.text,
                   "CONNECTIONS\r\n"
                   "CONNECTION 17 reader EDITOR RAW 127.0.0.1:4321 9 2 4294967297 456 123 80 24\r\n"
                   "CONNECTION 8 guest BBS TELNET unknown 0 0 0 0 0 0 0\r\n"
                   "CONNECTION 3 guest AUTH SSH unknown 10 11 0 0 0 0 0\r\n"
                   "END CONNECTIONS\r\n"));
    assert(runtime_connection_state(ssh).secret);
    ready = 1;
    assert(!runtime_connection_state(ssh).secret);
    secret_prompts(&peers, guest, ssh);
    runtime_peers_release(member);
    runtime_peers_release(guest);
    compare_reports(&peers, 1);
    assert(strstr(result.text, "CONNECTION 3 guest BBS SSH "));
    ssh->ssh = NULL;
    runtime_peers_release(ssh);
    runtime_peers_dispose(&peers);
    puts("PASS runtime reports: sparse slot order, transport, timing and output ownership");
    return 0;
}
