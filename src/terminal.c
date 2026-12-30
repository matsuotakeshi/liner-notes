#include "terminal.h"
#include "terminal_cells.h"
#include "command_word.h"
#include <string.h>
#include <openssl/crypto.h>
int terminal_init(Terminal *t, TerminalMode mode, ByteSink write, void *context) {
    memset(t, 0, sizeof(*t));
    t->mode = mode;
    t->write = write;
    t->context = context;
    return mode != TERMINAL_TELNET || telnet_init(&t->telnet, write, context);
}
int terminal_write(Terminal *t, const unsigned char *data, size_t size) {
    if (t->binary && !terminal_binary_ready(t)) {
        return 0;
    }
    return t->mode == TERMINAL_TELNET ? telnet_write(&t->telnet, data, size)
                                      : t->write(t->context, data, size);
}
void terminal_clear(Terminal *t) {
    OPENSSL_cleanse(t->line, sizeof(t->line));
    t->size = 0;
    terminal_charset_reset(&t->charset);
}
void terminal_dispose(Terminal *t) {
    terminal_charset_close(&t->charset);
    OPENSSL_cleanse(t, sizeof(*t));
}
void terminal_set_text_encoding(Terminal *t, int enabled) {
    if (t->text_encoding != enabled) {
        terminal_clear(t);
    }
    t->text_encoding = enabled;
}
static int legacy_text(const Terminal *t) {
    return t->text_encoding && t->charset.encoding != CHARSET_UTF8 && !t->binary;
}
int terminal_write_text(Terminal *t, const unsigned char *data, size_t size) {
    if (!legacy_text(t)) {
        return terminal_write(t, data, size);
    }

    unsigned char output[1024];
    size_t used = 0;
    while (size) {
        if (used > sizeof(output) - 8) {
            if (!terminal_write(t, output, used)) {
                return 0;
            }
            used = 0;
        }
        if (*data < 128) {
            /* ANSI and line controls are ASCII and pass through verbatim. */
            output[used++] = *data++;
            size--;
        } else {
            used += terminal_charset_print(&t->charset, &data, &size, output + used);
        }
    }
    return !used || terminal_write(t, output, used);
}
static unsigned erase_span_width(const unsigned char *p, size_t n) {
    unsigned cp = p[0];
    if (n >= 2 && (p[0] & 0xe0) == 0xc0) {
        cp = ((p[0] & 31) << 6) | (p[1] & 63);
    } else if (n >= 3 && (p[0] & 0xf0) == 0xe0) {
        cp = ((p[0] & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    } else if (n >= 4 && (p[0] & 0xf8) == 0xf0) {
        cp = ((p[0] & 7) << 18) | ((p[1] & 63) << 12) | ((p[2] & 63) << 6) | (p[3] & 63);
    }
    return terminal_erase_width(cp);
}
static int erase(Terminal *t, int echo) {
    if (t->charset.used) {
        terminal_charset_reset(&t->charset);
        return 1;
    }
    if (!t->size) {
        return 1;
    }
    size_t start = t->size - 1;
    while (start && ((unsigned char)t->line[start] & 0xc0) == 0x80) {
        start--;
    }
    unsigned width = erase_span_width((unsigned char *)t->line + start, t->size - start);
    OPENSSL_cleanse(t->line + start, t->size - start);
    t->size = start;
    const unsigned char rubout[] = "\b \b\b \b";
    return !echo || terminal_write(t, rubout, width * 3);
}
/* RAW commands use LF framing and permit an extra CR at the size limit.
 * No local editing, echo, translation or escape processing applies here. */
static int receive_raw(Terminal *t, unsigned char byte) {
    if (byte == '\n') {
        if (t->size && t->line[t->size - 1] == '\r') {
            t->line[--t->size] = 0;
        }
        return TERMINAL_LINE;
    }
    if (!byte || t->size >= INPUT_LINE_MAX + 1 || (t->size == INPUT_LINE_MAX && byte != '\r')) {
        return -1;
    }
    t->line[t->size++] = (char)byte;
    return 0;
}

/* The byte following CR can arrive after a switch to binary transfer. */
static int cr_suffix(Terminal *t, unsigned char byte) {
    if (!t->after_cr) {
        return 0;
    }
    t->after_cr = 0;
    return byte == '\n' || byte == 0;
}

static int receive_escape(Terminal *t, unsigned char byte) {
    /* Ignore bounded ANSI cursor-key sequences, never turn them into commands. */
    if (t->escape) {
        if (++t->escape_size > 32) {
            return -1;
        }
        if (t->escape == 1) {
            t->escape = (byte == '[' || byte == 'O') ? 2 : 0;
        } else if (byte >= 0x40 && byte <= 0x7e) {
            t->escape = 0;
        }
        return 0;
    }
    t->escape = 1;
    t->escape_size = 0;
    return 0;
}

static int server_echo(const Terminal *t) {
    return t->mode == TERMINAL_PLAIN || telnet_echo(&t->telnet);
}

int terminal_secret_ready(const Terminal *t) {
    return t->mode != TERMINAL_TELNET || server_echo(t);
}

static int finish_line(Terminal *t, unsigned char byte) {
    t->after_cr = byte == '\r';
    /* A newline is not secret data; keep the next prompt on a new line. */
    if (server_echo(t) && !terminal_write(t, (const unsigned char *)"\r\n", 2)) {
        return -1;
    }
    if (legacy_text(t) && (t->charset.used || t->charset.rejected)) {
        terminal_clear(t);
        return TERMINAL_ENCODING_ERROR;
    }
    return TERMINAL_LINE;
}

static void reject_line(Terminal *t) {
    terminal_clear(t);
    t->charset.rejected = 1;
}

static int receive_encoded(Terminal *t, unsigned char byte, int echo) {
    if (t->charset.rejected) {
        return 0;
    }
    unsigned char utf8[8];
    int length = terminal_charset_byte(&t->charset, byte, utf8);
    if (length < 0 || (length > 0 && (size_t)length > INPUT_LINE_MAX - t->size)) {
        reject_line(t);
        OPENSSL_cleanse(utf8, sizeof(utf8));
        return 0;
    }
    if (length == 0) {
        return 0;
    }
    memcpy(t->line + t->size, utf8, (size_t)length);
    t->size += (size_t)length;
    int ok = !echo || terminal_write_text(t, utf8, (size_t)length);
    OPENSSL_cleanse(utf8, sizeof(utf8));
    return ok ? 0 : -1;
}

/* Only the first byte of a character can be a command letter. A trailing
 * byte in a legacy encoding can have the same value as an ASCII letter. */
static int append_line_byte(Terminal *t, unsigned char byte, int echo, int secret) {
    if (t->uppercase && !secret && !t->charset.used) {
        byte = command_ascii_upper(byte);
    }
    if (legacy_text(t)) {
        return receive_encoded(t, byte, echo);
    }
    if (t->size >= INPUT_LINE_MAX) {
        return -1;
    }
    t->line[t->size++] = (char)byte;
    return !echo || terminal_write(t, &byte, 1) ? 0 : -1;
}

static int receive_line_byte(Terminal *t, unsigned char byte, int echo, int secret) {
    if (byte == 8 || byte == 127) {
        return erase(t, echo) ? 0 : -1;
    }
    if (byte == '\r' || byte == '\n') {
        return finish_line(t, byte);
    }
    if (byte == 3) {
        terminal_clear(t);
        memcpy(t->line, "STOP", 4);
        t->size = 4;
        return TERMINAL_LINE;
    }
    if (byte < 32) {
        if (legacy_text(t) && t->charset.used) {
            reject_line(t);
        }
        return 0;
    }
    return append_line_byte(t, byte, echo, secret);
}

/* Telnet EL and Ctrl-U discard any unfinished character before erasing
 * the buffered line. Stop at the first echo failure. */
static int erase_line(Terminal *t, int echo) {
    terminal_charset_reset(&t->charset);
    while (t->size) {
        if (!erase(t, echo)) {
            return -1;
        }
    }
    return 0;
}

static int receive_key(Terminal *t, unsigned char byte) {
    if (!byte || byte >= 128) {
        return 0;
    }
    t->key = byte;
    t->after_cr = byte == '\r';
    return TERMINAL_KEY;
}

/* Decode the transport once. Text and binary consumers apply different
 * rules to edit events and negotiation changes. */
static int transport_event(Terminal *t, unsigned char *byte) {
    if (t->mode == TERMINAL_TELNET) {
        return telnet_receive(&t->telnet, *byte, byte);
    }
    return TN_DATA;
}

int terminal_receive(Terminal *t, unsigned char byte, int secret) {
    int event = transport_event(t, &byte);
    if (event <= 0) {
        return event;
    }
    if (t->mode == TERMINAL_RAW && !t->keys) {
        return receive_raw(t, byte);
    }
    int echo = !secret && server_echo(t);
    if (cr_suffix(t, byte)) {
        return 0;
    }
    if (t->keys && event == TN_ERASE) {
        byte = 8;
    } else if (event == TN_ERASE) {
        return erase(t, echo) ? 0 : -1;
    }
    if (event == TN_KILL || byte == 21) {
        return erase_line(t, echo);
    }
    if (t->escape || byte == 27) {
        return receive_escape(t, byte);
    }
    return t->keys ? receive_key(t, byte) : receive_line_byte(t, byte, echo, secret);
}

int terminal_receive_interrupt(Terminal *t, const unsigned char *data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        int event = terminal_receive(t, data[i], 0);
        if (event < 0) {
            return -1;
        }
        if (event > 0 || t->size) {
            return 1;
        }
    }
    return 0;
}

int terminal_binary_ready(const Terminal *t) {
    return t->mode != TERMINAL_TELNET || telnet_binary(&t->telnet);
}
void terminal_set_binary(Terminal *t, int enabled) {
    if (t->binary == enabled) {
        return;
    }
    t->binary = enabled;
    terminal_clear(t);
    t->escape = 0;
    t->escape_size = 0;
    if (!enabled) {
        t->after_cr = 0;
    }
}
int terminal_binary_receive(Terminal *t, unsigned char byte, unsigned char *out) {
    int event = transport_event(t, &byte);
    if (event < 0 || !terminal_binary_ready(t)) {
        return -1;
    }
    if (event != TN_DATA) {
        return 0;
    }
    /* Entry's CRLF/CRNUL may have been buffered while authorization ran.
     * Frames always start with nonzero '~', so this cannot eat a header byte. */
    if (cr_suffix(t, byte)) {
        return 0;
    }
    *out = byte;
    return 1;
}
