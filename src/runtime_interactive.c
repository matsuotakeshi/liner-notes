#define _POSIX_C_SOURCE 200809L
#include "runtime_interactive.h"
#include "runtime_display.h"
#include "runtime_stream.h"

void runtime_interactive_restore(void *context, TerminalEncoding saved) {
    Connection *c = context;
    if (!c->charset_explicit) {
        runtime_display_restore(&c->app, &c->terminal, saved, c->initial_encoding);
    }
}

static unsigned online(void *context) {
    const Connection *c = context;
    return c->owner->occupied;
}

static int drained(void *context) {
    const Connection *c = context;
    return c->io.pending.queued == 0;
}

SessionIO runtime_interactive_io(Connection *c) {
    return (SessionIO){
        .context = c, .write = runtime_interactive_write, .online = online, .drained = drained};
}

int runtime_interactive_write(void *context, const char *data, size_t size) {
    Connection *c = context;
    Terminal *t = &c->terminal;
    terminal_set_binary(t, session_binary_output(&c->app));
    /* The sink only queues bytes. One UI snapshot covers this write and
     * any redraw, but must not survive a return to the session. */
    int interactive = runtime_interactive_transport(&c->app, t);
    SessionUiSnapshot ui = {0};
    if (interactive || (t->mode != TERMINAL_RAW && t->size)) {
        ui = session_ui_snapshot(&c->app);
    }
    terminal_set_text_encoding(t, interactive && ui.menu);
    if (!terminal_write_text(t, (const unsigned char *)data, size)) {
        return 0;
    }
    /* Encoding changes can clear the line. Recheck its size after the write. */
    if (ui.redraw && t->size && t->mode != TERMINAL_RAW) {
        return terminal_write_text(t, (const unsigned char *)t->line, t->size);
    }
    return 1;
}

static int handle_scan_input(Connection *c, uint64_t now) {
    int stop = terminal_receive_interrupt(&c->terminal, c->io.input, c->io.used);
    if (stop < 0) {
        return 0;
    }
    if (stop) {
        connection_input(&c->clock, now);
        runtime_stream_discard_typeahead(c);
        session_scan_stop(&c->app);
    } else {
        runtime_io_discard_input(&c->io);
    }
    return 1;
}

typedef enum { INPUT_CONTINUE, INPUT_COMPLETE, INPUT_DISCONNECT } InputStep;

static InputStep receive_frame_byte(Connection *c, unsigned char input, uint64_t now) {
    Session *s = &c->app;
    unsigned char byte;
    int decoded = terminal_binary_receive(&c->terminal, input, &byte);
    if (decoded < 0) {
        return INPUT_DISCONNECT;
    }
    int complete = decoded ? session_binary_byte(s, byte, now) : 0;
    if (!s->core.active || complete < 0) {
        return INPUT_DISCONNECT;
    }
    return complete ? INPUT_COMPLETE : INPUT_CONTINUE;
}

/* Apply a completed terminal event under the current prompt, then check the
 * next prompt's echo policy before decoding any remaining bytes. */
static void dispatch_terminal_event(Connection *c, int result, uint64_t now) {
    Session *s = &c->app;
    Terminal *t = &c->terminal;
    s->connection.binary_allowed = terminal_binary_ready(t);
    if (result == TERMINAL_KEY) {
        session_key(s, t->key, now);
    } else if (result == TERMINAL_ENCODING_ERROR) {
        runtime_display_retry(s, t->charset.encoding);
    } else if (!runtime_display_command(s, t, &c->charset_explicit)) {
        session_line(s, t->line, t->size, now);
    }
    terminal_clear(t);
    /* A completed command may have just switched to secret input. */
    if (session_secret(s) && !terminal_secret_ready(t)) {
        session_abort(s);
    }
}

static InputStep receive_text_byte(Connection *c, unsigned char input, uint64_t now) {
    Session *s = &c->app;
    Terminal *t = &c->terminal;
    TerminalWindow before = terminal_window(t);
    size_t old_size = t->size;
    /* The decoder can change Telnet echo and dimensions, but only dispatch
     * below can switch prompts. Use one UI decision for this byte. */
    SessionTextInput mode = session_text_input(s, t->line, t->size);
    t->uppercase = mode.uppercase;
    t->keys = mode.keys;
    int result = terminal_receive(t, input, mode.secret);
    if (result > 0 || t->size != old_size) {
        connection_input(&c->clock, now);
    }
    runtime_stream_naws(c, NULL, before);
    if (result < 0 || (mode.secret && !terminal_secret_ready(t))) {
        return INPUT_DISCONNECT;
    }
    if (!result) {
        return INPUT_CONTINUE;
    }
    dispatch_terminal_event(c, result, now);
    return INPUT_COMPLETE;
}

/* Test output space before asking the UI about a pending input hold.
 * Polling and decoding must agree, even after a tick produces new output. */
static int can_process_input(const Connection *c) {
    return runtime_io_output_ready(&c->io) && session_ready(&c->app);
}

int runtime_interactive_buffered(const Connection *c) {
    return c->io.used && can_process_input(c);
}

/* A buffered stop key takes priority over starting the next article. */
static int tick_interactive(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    if (allow_input && c->io.used && session_auto_read(s) && !handle_scan_input(c, now)) {
        return 0;
    }
    /* The stop key may have ended the scan. Only a stalled scan needs
     * the deadline-only path, and it still has to observe that change. */
    int blocked = (!allow_input && c->io.used) || !runtime_io_output_ready(&c->io);
    if (blocked && session_auto_read(s)) {
        session_tick_deadlines(s, now);
    } else {
        session_tick(s, now);
    }
    return s->core.active;
}

/* A tick can switch binary mode without receiving a byte. In that case
 * terminal_set_binary still owns the partial line and CR state. */
static int prepare_decoder(Connection *c) {
    int binary = c->app.connection.binary;
    if (!c->io.used && c->terminal.binary == binary) {
        return 0;
    }
    if (!can_process_input(c)) {
        return 0;
    }
    terminal_set_binary(&c->terminal, binary);
    return c->io.used != 0;
}

/* Process at most one frame or terminal event per tick. On a decoder failure
 * the caller drops the entire buffer. Otherwise retain the unconsumed suffix. */
int runtime_interactive_advance(Connection *c, uint64_t now, int allow_input) {
    Session *s = &c->app;
    terminal_set_text_encoding(&c->terminal, runtime_interactive_text(&c->app, &c->terminal));
    if (!tick_interactive(c, now, allow_input)) {
        return 0;
    }
    if (!allow_input || !prepare_decoder(c)) {
        return 1;
    }
    size_t consumed = 0;
    while (consumed < c->io.used) {
        unsigned char input = c->io.input[consumed++];
        InputStep step = s->connection.binary ? receive_frame_byte(c, input, now)
                                              : receive_text_byte(c, input, now);
        if (step == INPUT_DISCONNECT) {
            return 0;
        }
        if (step == INPUT_COMPLETE) {
            break;
        }
    }
    runtime_io_consume(&c->io, consumed);
    return s->core.active;
}
