#ifndef TERMINAL_H
#define TERMINAL_H
#include "telnet.h"
#include "terminal_charset.h"
#include "app_limits.h"
/* PLAIN is usable by a future serial/PTY adapter; it is not a COM driver. */
typedef enum { TERMINAL_RAW, TERMINAL_TELNET, TERMINAL_PLAIN } TerminalMode;
typedef struct {
    TerminalMode mode;
    Telnet telnet;
    ByteSink write;
    void *context;
    char line[INPUT_LINE_MAX + 2]; /* INPUT_LINE_MAX data bytes, optional raw CR, and terminator */
    size_t size;
    int after_cr, escape, binary, uppercase, keys;
    unsigned char key;
    unsigned escape_size;
    int text_encoding;
    TerminalCharset charset;
} Terminal;
int terminal_init(Terminal *, TerminalMode, ByteSink, void *);
int terminal_write(Terminal *, const unsigned char *, size_t);
int terminal_write_text(Terminal *, const unsigned char *, size_t);
void terminal_set_text_encoding(Terminal *, int);
/* Raw NAWS values. Compare snapshots across a decoder step before
 * normalizing either dimension. SSH sizes arrive through the PTY channel. */
typedef struct {
    unsigned columns, rows;
} TerminalWindow;

static inline TerminalWindow terminal_window(const Terminal *t) {
    if (t->mode != TERMINAL_TELNET) {
        return (TerminalWindow){0};
    }
    return (TerminalWindow){t->telnet.width, t->telnet.height};
}

/* Only Telnet requires an affirmative ECHO negotiation before secret
 * input. Check after decoding and again when entering a new prompt. */
int terminal_secret_ready(const Terminal *t);
int terminal_binary_ready(const Terminal *);
void terminal_set_binary(Terminal *, int);
/* Decoded binary byte; no echo, CR translation, ANSI editing or EC/EL. */
int terminal_binary_receive(Terminal *, unsigned char, unsigned char *);
/* A positive result is a line, a key, or a recoverable encoding error.
 * Call terminal_clear after processing a result, before further input.
 * secret is sampled for EVERY byte, never once per received packet. */
int terminal_receive(Terminal *, unsigned char, int secret);
/**
 * Decode non-secret input only up to the first character or terminal event.
 * Return 1 on interruption, 0 for control or incomplete input, -1 on failure.
 * The caller discards the entire buffer on success and clears the line on
 * interruption. Never use for command parsing or password input.
 */
int terminal_receive_interrupt(Terminal *t, const unsigned char *data, size_t size);
enum { TERMINAL_LINE = 1, TERMINAL_KEY = 2, TERMINAL_ENCODING_ERROR = 3 };
void terminal_clear(Terminal *);
void terminal_dispose(Terminal *);
#endif
