#define _POSIX_C_SOURCE 200809L
#include "runtime_report.h"
#include "connection_protocol.h"
#include <stdio.h>
#include <string.h>

ConnectionState runtime_connection_state(const Connection *c) {
    const Session *s = &c->app;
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

static void summarize_connection(const Connection *c, ConnectionSummary *row,
                                 uint64_t (*now_ms)(void)) {
    ConnectionState state = runtime_connection_state(c);
    memset(row, 0, sizeof(*row));
    row->id = c->app.core.id;
    row->mode = connection_mode(&state);
    row->telnet = c->ssh ? 2 : c->terminal.mode == TERMINAL_TELNET;
    snprintf(row->login, sizeof(row->login), "%s",
             c->app.core.user ? c->app.core.username : "guest");
    snprintf(row->peer, sizeof(row->peer), "%s", c->peer);
    row->elapsed = connection_elapsed(now_ms(), c->clock.started) / 1000;
    row->idle = connection_elapsed(now_ms(), c->clock.last_input) / 1000;
    row->rx = c->io.rx_bytes;
    row->tx = c->io.tx_bytes;
    row->queued = c->io.pending.queued;
    row->columns = c->app.connection.columns;
    row->rows = c->app.connection.rows;
}

/** The table capacity and the page both use CONNECTION_MAX. Stream RAW rows
 * one at a time so a report never needs an additional full page on the stack.
 */
void runtime_report_connections(const RuntimePeers *peers, BoardResult *result,
                                uint64_t (*now_ms)(void)) {
    ConnectionReport report = {0};
    if (!result->structured) {
        report = connection_protocol_begin(result->text, sizeof(result->text));
    }
    ConnectionCursor cursor = {0};
    size_t count = 0;
    while (runtime_peers_next(peers, &cursor)) {
        ConnectionSummary temporary;
        ConnectionSummary *row = result->structured ? &result->page.data.connections.rows[count]
                                                    : &temporary;
        summarize_connection(cursor.current, row, now_ms);
        if (!result->structured) {
            connection_protocol_append(&report, row);
        }
        count++;
    }
    if (result->structured) {
        result->page.kind = OPERATION_PAGE_CONNECTIONS;
        result->page.data.connections.count = count;
    } else if (!connection_protocol_finish(&report)) {
        result->feedback.failed = 1;
        strcpy(result->text, "ERR connection report\r\n");
    }
}
