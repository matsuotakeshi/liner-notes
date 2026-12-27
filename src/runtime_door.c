#define _POSIX_C_SOURCE 200809L
#include "runtime_door.h"
#include "runtime_stream.h"
#include "door_protocol.h"
#include "door_diagnostics.h"
#include <string.h>

void runtime_door_stop(Connection *c) {
    door_stop(c->door);
    c->door = NULL;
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

void runtime_door_result(const RuntimePeers *peers, BoardResult *r, uint64_t (*now_ms)(void)) {
    if (!r->service_number) {
        door_list_result(r);
        return;
    }
    Connection *c = runtime_peers_at(peers, r->slot);
    if (!c) {
        return;
    }
    Session *s = &c->app;
    if (!runtime_peer_transport_matches(c, r->session) || !s->core.user || s->core.closing ||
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
    runtime_stream_discard_typeahead(c);
    session_scan_pause(s);
    if (!session_notice(s, SESSION_NOTICE_DOOR, 0, 0, 0, r->text, sizeof(r->text))) {
        session_abort(s);
    }
}

int runtime_door_advance(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    if (!runtime_stream_prepare(c)) {
        return 0;
    }
    TerminalWindow before = terminal_window(&c->terminal);
    RuntimeStreamResult result = runtime_stream_forward(c, RUNTIME_STREAM_DOOR, now, allow_input);
    if (result == RUNTIME_STREAM_DISCONNECT) {
        return 0;
    }
    int done = result == RUNTIME_STREAM_RETURN_TO_BBS;
    runtime_stream_naws(c, done ? NULL : c->door, before);
    if (!done && runtime_io_output_ready(&c->io)) {
        done = door_pump(c->door, runtime_stream_write, c, now);
    }
    if (done) {
        runtime_door_stop(c);
        s->connection.door = 0;
        runtime_stream_discard_typeahead(c);
        terminal_set_binary(&c->terminal, 0);
        session_door_finish(s);
    }
    return 1;
}
