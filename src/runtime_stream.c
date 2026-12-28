#define _POSIX_C_SOURCE 200809L
#include "runtime_stream.h"

/* Use the session's normalized dimensions for both transports. A vanished
 * PTY is handled by door_pump and must not end the BBS connection. */
void runtime_stream_dimensions(Session *s, Door *door, unsigned columns, unsigned rows) {
    session_dimensions(s, columns, rows);
    if (door) {
        (void)door_resize(door, s->connection.columns, s->connection.rows);
    }
}

/* Compare the raw reports first: no NAWS means keep the member's settings. */
void runtime_stream_naws(Connection *c, Door *door, TerminalWindow before) {
    TerminalWindow after = terminal_window(&c->terminal);
    if (before.columns != after.columns || before.rows != after.rows) {
        runtime_stream_dimensions(&c->app, door, after.columns, after.rows);
    }
}

void runtime_stream_discard_typeahead(Connection *c) {
    runtime_io_discard_input(&c->io);
    terminal_clear(&c->terminal);
}

int runtime_stream_prepare(Connection *c) {
    if (!session_core_live(&c->app.core)) {
        return 0;
    }
    terminal_set_binary(&c->terminal, 1);
    return 1;
}

int runtime_stream_write(void *context, const unsigned char *bytes, size_t size) {
    Connection *c = context;
    return terminal_write(&c->terminal, bytes, size);
}

/* Only decoded Door input refreshes the clock here. During a transfer the
 * caller records activity even if the helper is waiting for the peer. */
static RuntimeStreamResult deliver_byte(Connection *c, RuntimeStreamTarget target,
                                        unsigned char byte, uint64_t now) {
    if (target != RUNTIME_STREAM_DOOR) {
        return zhost_input(c->transfer.host, byte) ? RUNTIME_STREAM_CONTINUE
                                                   : RUNTIME_STREAM_DISCONNECT;
    }
    connection_input(&c->clock, now);
    if (byte == 29 || !door_input(c->door, byte)) {
        return RUNTIME_STREAM_RETURN_TO_BBS;
    }
    return RUNTIME_STREAM_CONTINUE;
}

RuntimeStreamResult runtime_stream_forward(Connection *c, RuntimeStreamTarget target, uint64_t now,
                                           int allow_input) {
    size_t consumed = 0;
    RuntimeStreamResult result = RUNTIME_STREAM_CONTINUE;
    while (allow_input && consumed < c->io.used) {
        /* Even a Telnet control byte must wait if the destination is full. */
        int room =
            target == RUNTIME_STREAM_DOOR ? door_room(c->door) : zhost_room(c->transfer.host);
        if (!room) {
            break;
        }
        unsigned char byte;
        int decoded = terminal_binary_receive(&c->terminal, c->io.input[consumed++], &byte);
        if (decoded < 0) {
            return RUNTIME_STREAM_DISCONNECT;
        }
        if (!decoded) {
            continue;
        }
        result = deliver_byte(c, target, byte, now);
        if (result != RUNTIME_STREAM_CONTINUE) {
            break;
        }
    }
    if (result != RUNTIME_STREAM_DISCONNECT) {
        runtime_io_consume(&c->io, consumed);
    }
    return result;
}
