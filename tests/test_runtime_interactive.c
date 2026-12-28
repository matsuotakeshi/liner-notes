/* Joined to the stream test so both paths use the same terminal, connection
 * storage and transport traps. Script only the session side of each handoff. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_interactive.h"
#include "runtime_display.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int scanning, hold, secret, keys;
static unsigned ticks, deadlines, stops, queries, lines, frames;
static char last[32];
static RuntimeIo *fill_on_tick;
static SessionUiSnapshot view = {.menu = 1};
static unsigned snapshots;

SessionUiSnapshot session_ui_snapshot(const Session *s) {
    (void)s;
    snapshots++;
    return view;
}

int session_auto_read(const Session *s) {
    (void)s;
    return scanning;
}

int session_ready(const Session *s) {
    (void)s;
    queries++;
    return !hold;
}

void session_scan_stop(Session *s) {
    (void)s;
    assert(scanning);
    stops++;
    scanning = 0;
}

void session_tick(Session *s, uint64_t now) {
    (void)s;
    assert(now);
    ticks++;
    if (fill_on_tick) {
        fill_on_tick->pending.queued = sizeof(fill_on_tick->output) / 2 + 1;
        fill_on_tick = NULL;
    }
}

void session_tick_deadlines(Session *s, uint64_t now) {
    (void)s;
    assert(now && scanning);
    deadlines++;
}

int session_secret(const Session *s) {
    (void)s;
    return secret;
}

SessionTextInput session_text_input(const Session *s, const char *line, size_t size) {
    (void)s;
    (void)line;
    (void)size;
    return (SessionTextInput){.secret = secret, .keys = keys};
}

void session_abort(Session *s) {
    s->core.active = 0;
}

int session_line(Session *s, const char *text, size_t size, uint64_t now) {
    (void)s;
    assert(now && size < sizeof(last));
    lines++;
    memcpy(last, text, size);
    last[size] = 0;
    secret = !strcmp(last, "secret");
    return 1;
}

void session_key(Session *s, unsigned char key, uint64_t now) {
    (void)s;
    assert(now && keys && key == 'k');
    keys = 0;
}

int session_binary_byte(Session *s, unsigned char byte, uint64_t now) {
    assert(now);
    if (byte == '!') {
        return -1;
    }
    assert(byte == '~' || byte == 0);
    if (!byte) {
        frames++;
        s->connection.binary = 0;
        return 1;
    }
    return 0;
}

static Connection *restoring;
static unsigned restores;

void runtime_display_restore(Session *s, Terminal *t, TerminalEncoding saved,
                             TerminalEncoding fallback) {
    assert(restoring && s == &restoring->app && t == &restoring->terminal);
    assert(fallback == CHARSET_EUC_JP);
    assert(saved == (restores ? CHARSET_UNSET : CHARSET_SHIFT_JIS));
    restores++;
}

static void restore_preferences(Connection *c) {
    restoring = c;
    c->initial_encoding = CHARSET_EUC_JP;
    runtime_interactive_restore(c, CHARSET_SHIFT_JIS);
    runtime_interactive_restore(c, CHARSET_UNSET);
    assert(restores == 2);
    c->charset_explicit = 1;
    runtime_interactive_restore(c, CHARSET_CP932);
    runtime_interactive_restore(c, CHARSET_UNSET);
    assert(restores == 2);
    restoring = NULL;
}

void runtime_display_retry(Session *s, TerminalEncoding encoding) {
    (void)s;
    (void)encoding;
    abort();
}

int runtime_display_command(Session *s, Terminal *t, int *explicit_choice) {
    (void)s;
    (void)t;
    (void)explicit_choice;
    return 0;
}

static void load(Connection *c, const char *data, size_t size) {
    assert(!c->io.used && size <= sizeof(c->io.input));
    memcpy(c->io.input, data, size);
    c->io.used = size;
}

static void scan_priority(Connection *c) {
    scanning = 1;
    assert(!runtime_interactive_buffered(c) && !queries);
    load(c, "xignore", 7);
    assert(runtime_interactive_advance(c, 1, 0));
    assert(deadlines == 1 && !ticks && !stops && c->io.used == 7);
    c->io.pending.queued = sizeof(c->io.output) / 2 + 1;
    assert(!runtime_interactive_buffered(c) && !queries);
    assert(runtime_interactive_advance(c, 2, 1));
    assert(stops == 1 && ticks == 1 && deadlines == 1);
    assert(!c->io.used && !c->terminal.size && c->clock.last_input == 2);
    assert(!queries && !lines);
    scanning = 1;
    assert(runtime_interactive_advance(c, 3, 1));
    assert(deadlines == 2 && ticks == 1 && stops == 1);
    scanning = 0;
    runtime_io_discard_output(&c->io);
}

static void queued_prompts(Connection *c) {
    keys = 1;
    hold = 1;
    const char data[] = "ksecret\r\nhidden\r\nnext\n";
    load(c, data, sizeof(data) - 1);
    assert(!runtime_interactive_buffered(c));
    assert(runtime_interactive_advance(c, 4, 1));
    assert(c->io.used == sizeof(data) - 1 && keys);
    hold = 0;
    assert(runtime_interactive_buffered(c));
    fill_on_tick = &c->io;
    assert(runtime_interactive_advance(c, 5, 1));
    assert(!fill_on_tick && keys && c->io.used == sizeof(data) - 1);
    runtime_io_discard_output(&c->io);
    assert(runtime_interactive_advance(c, 5, 1));
    assert(!keys && !lines && c->io.used == sizeof(data) - 2);
    assert(runtime_interactive_advance(c, 6, 1));
    assert(lines == 1 && secret && c->io.input[0] == '\n');
    runtime_io_discard_output(&c->io);
    assert(runtime_interactive_advance(c, 7, 1));
    assert(lines == 2 && !secret && !strcmp(last, "hidden"));
    assert(c->io.pending.queued == 2 && !memcmp(c->io.output, "\r\n", 2));
    assert(runtime_interactive_advance(c, 8, 1));
    assert(lines == 3 && !strcmp(last, "next") && !c->io.used);
    assert(c->clock.last_input == 8);
}

static void idle_mode_changes(Connection *c) {
    Terminal *t = &c->terminal;
    unsigned before = ticks, ready_before = queries;
    assert(!c->io.used && !t->binary);
    t->line[0] = 'x';
    t->size = 1;
    assert(runtime_interactive_advance(c, 8, 1));
    assert(queries == ready_before && t->size == 1 && t->line[0] == 'x');

    /* No bytes are waiting, but the decoder still has to change modes.
     * Preserve the draft until both the transport and the UI permit it. */
    c->app.connection.binary = 1;
    assert(runtime_interactive_advance(c, 8, 0));
    assert(!t->binary && t->size == 1);
    hold = 1;
    assert(runtime_interactive_advance(c, 8, 1));
    assert(!t->binary && t->size == 1);
    hold = 0;
    fill_on_tick = &c->io;
    assert(runtime_interactive_advance(c, 8, 1));
    assert(!t->binary && t->size == 1);
    runtime_io_discard_output(&c->io);
    assert(runtime_interactive_advance(c, 8, 1));
    assert(t->binary && !t->size);
    t->after_cr = 1;
    ready_before = queries;
    assert(runtime_interactive_advance(c, 8, 1));
    assert(queries == ready_before && t->binary && t->after_cr);
    c->app.connection.binary = 0;
    assert(runtime_interactive_advance(c, 8, 1));
    assert(!t->binary && !t->after_cr);
    assert(ticks == before + 7 && !c->io.used && c->clock.last_input == 8);
}

static void frame_boundary(Connection *c) {
    c->app.connection.binary = 1;
    c->terminal.after_cr = 1;
    load(c, "\n~", 2);
    assert(runtime_interactive_advance(c, 9, 1));
    assert(!frames && !c->io.used && c->terminal.binary);
    load(c, "\0ok\n", 4);
    assert(runtime_interactive_advance(c, 10, 1));
    assert(frames == 1 && lines == 3 && c->io.used == 3);
    assert(c->clock.last_input == 8);
    assert(runtime_interactive_advance(c, 11, 1));
    assert(lines == 4 && !strcmp(last, "ok") && !c->io.used);
    c->app.connection.binary = 1;
    load(c, "!tail", 5);
    assert(!runtime_interactive_advance(c, 12, 1));
    assert(c->io.used == 5 && lines == 4);
}

static void output_redraw(Connection *c) {
    RuntimePeers owner = {.occupied = 3};
    c->owner = &owner;
    SessionIO callbacks = runtime_interactive_io(c);
    assert(callbacks.context == c && callbacks.online(callbacks.context) == 3);
    owner.occupied--;
    assert(callbacks.online(callbacks.context) == 2);
    Terminal *t = &c->terminal;
    RuntimeIo *io = &c->io;
    assert(terminal_init(t, TERMINAL_PLAIN, runtime_io_queue, io));
    assert(callbacks.drained(callbacks.context));
    terminal_set_text_encoding(t, 1);
    const char draft[] = "ECHO \xe6\x97\xa5";
    memcpy(t->line, draft, sizeof(draft));
    t->size = sizeof(draft) - 1;
    view.redraw = 1;
    snapshots = 0;
    assert(callbacks.write(callbacks.context, "> ", 2));
    assert(snapshots == 1 && !callbacks.drained(callbacks.context));
    assert(io->pending.queued == 2 + t->size);
    assert(!memcmp(io->output, "> ", 2));
    assert(!memcmp(io->output + 2, draft, sizeof(draft) - 1));
    assert(connection_output_consume(&io->pending, io->pending.queued));
    assert(callbacks.drained(callbacks.context));

    /* An adapter can withhold redraw while keeping its partially edited line. */
    view.redraw = 0;
    assert(callbacks.write(callbacks.context, "notice", 6));
    assert(snapshots == 2 && io->pending.queued == 6 && t->size == sizeof(draft) - 1);
    runtime_io_discard_output(io);

    /* A successful prompt does not imply room for the pending line. */
    view.redraw = 1;
    io->pending.highwater = io->pending.queued = sizeof(io->output) - 1;
    assert(!callbacks.write(callbacks.context, ">", 1));
    assert(io->pending.queued == sizeof(io->output));
    assert(io->output[sizeof(io->output) - 1] == '>');
    assert(!callbacks.write(callbacks.context, "!", 1));
    assert(io->output[sizeof(io->output) - 1] == '>');
    runtime_io_discard_output(io);

    /* A change of text policy clears the draft before it could be copied. */
    view.menu = 0;
    assert(callbacks.write(callbacks.context, "x", 1));
    assert(!t->text_encoding && !t->size && io->pending.queued == 1);
    terminal_dispose(t);
    runtime_io_dispose(io);
    c->owner = NULL;
}

static void output_protocols(Connection *c) {
    Terminal *t = &c->terminal;
    RuntimeIo *io = &c->io;
    view = (SessionUiSnapshot){.menu = 1, .redraw = 1};
    snapshots = 0;
    assert(terminal_init(t, TERMINAL_RAW, runtime_io_queue, io));
    t->line[0] = 'x';
    t->size = 1;
    assert(runtime_interactive_write(c, "\x00\xff", 2));
    assert(!snapshots && !t->text_encoding && io->pending.queued == 2);
    assert(!memcmp(io->output, "\x00\xff", 2));
    terminal_dispose(t);
    runtime_io_dispose(io);

    assert(terminal_init(t, TERMINAL_PLAIN, runtime_io_queue, io));
    c->app.connection.legacy_connector = 1;
    assert(runtime_interactive_write(c, "a", 1));
    c->app.connection.legacy_connector = 0;
    c->app.connection.connector_token[0] = 't';
    assert(runtime_interactive_write(c, "b", 1));
    assert(!snapshots && !t->text_encoding && io->pending.queued == 2);
    c->app.connection.connector_token[0] = 0;
    terminal_set_text_encoding(t, 1);
    t->line[0] = 'x';
    t->size = 1;
    c->app.connection.door = 1;
    assert(runtime_interactive_write(c, "d", 1));
    assert(t->binary && !t->size && snapshots == 1 && io->pending.queued == 3);
    assert(!memcmp(io->output, "abd", 3));
    c->app.connection.door = 0;
    terminal_dispose(t);
    runtime_io_dispose(io);
}

void test_runtime_interactive(Connection *c) {
    assert(terminal_init(&c->terminal, TERMINAL_PLAIN, runtime_io_queue, &c->io));
    c->app.core.active = 1;
    scan_priority(c);
    queued_prompts(c);
    idle_mode_changes(c);
    frame_boundary(c);
    terminal_dispose(&c->terminal);
    runtime_io_dispose(&c->io);
    /* No data from the following prompt may be decoded without ECHO. */
    memset(c, 0, sizeof(*c));
    c->app.core.active = 1;
    assert(terminal_init(&c->terminal, TERMINAL_TELNET, runtime_io_queue, &c->io));
    scanning = 1;
    load(c, "\xff\xf1", 2);
    assert(runtime_interactive_advance(c, 13, 1));
    assert(scanning && stops == 1 && !c->io.used && !c->clock.last_input);
    scanning = 0;
    load(c, "secret\nunread", 13);
    assert(!runtime_interactive_advance(c, 14, 1));
    assert(!c->app.core.active && secret && lines == 5 && c->io.used == 6);
    assert(!memcmp(c->io.input, "unread", 6));
    terminal_dispose(&c->terminal);
    runtime_io_dispose(&c->io);
    memset(c, 0, sizeof(*c));
    secret = 0;
    output_redraw(c);
    output_protocols(c);
    restore_preferences(c);
    puts("PASS runtime output: snapshot, pending line, capacity, wire and binary modes");
    puts("PASS runtime input: scan priority, holds, prompts, frame boundaries and errors");
}
