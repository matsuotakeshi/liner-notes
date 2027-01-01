#include "terminal.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    unsigned char data[256];
    size_t size;
} Capture;
static int capture(void *context, const unsigned char *data, size_t size) {
    Capture *out = context;
    assert(size <= sizeof(out->data) - out->size);
    memcpy(out->data + out->size, data, size);
    out->size += size;
    return 1;
}

/* ECHO can change within a packet. Only negotiated, complete NAWS
 * reports can affect the size seen by the next prompt. */
static void prompt_negotiation(void) {
    Terminal t;
    Capture out = {0};
    assert(terminal_init(&t, TERMINAL_TELNET, capture, &out));
    const unsigned char enable[] = {255, 253, 1, 255, 251, 31};
    const unsigned char size[] = {255, 250, 31, 0, 88, 0, 28, 255, 240};
    const unsigned char disable[] = {255, 254, 1, 255, 252, 31};
    for (size_t i = 0; i < sizeof(enable); i++) {
        assert(!terminal_receive(&t, enable[i], 0));
        assert(terminal_secret_ready(&t) == (i >= 2));
    }
    for (size_t i = 0; i < sizeof(size); i++) {
        TerminalWindow initial = terminal_window(&t);
        assert(!initial.columns && !initial.rows);
        assert(!terminal_receive(&t, size[i], 0));
    }
    TerminalWindow report = terminal_window(&t);
    assert(report.columns == 88 && report.rows == 28);
    /* A second window may contain escaped IAC. Until SE even a complete
     * four-byte payload must leave the previous negotiated size in force. */
    const unsigned char resize[] = {255, 250, 31, 0, 255, 255, 0, 29, 255, 240};
    for (size_t i = 0; i < sizeof(resize); i++) {
        TerminalWindow before = terminal_window(&t);
        assert(before.columns == 88 && before.rows == 28);
        assert(!terminal_receive(&t, resize[i], 0));
    }
    report = terminal_window(&t);
    assert(report.columns == 255 && report.rows == 29);
    size_t start = out.size;
    assert(!terminal_receive(&t, 'a', 0));
    assert(!terminal_receive(&t, 'b', 1));
    assert(terminal_receive(&t, '\r', 1) == TERMINAL_LINE);
    assert(out.size == start + 3 && !memcmp(out.data + start, "a\r\n", 3));
    terminal_clear(&t);
    for (size_t i = 0; i < sizeof(disable); i++) {
        assert(!terminal_receive(&t, disable[i], 0));
        assert(terminal_secret_ready(&t) == (i < 2));
        TerminalWindow current = terminal_window(&t);
        assert(current.columns == (i < 5 ? report.columns : 0u));
        assert(current.rows == (i < 5 ? report.rows : 0u));
    }
    start = out.size;
    assert(!terminal_receive(&t, 'c', 0));
    assert(terminal_receive(&t, '\r', 0) == TERMINAL_LINE);
    assert(out.size == start);
    terminal_dispose(&t);

    const TerminalMode modes[] = {TERMINAL_RAW, TERMINAL_PLAIN};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        assert(terminal_init(&t, modes[i], capture, &out));
        assert(terminal_secret_ready(&t));
        TerminalWindow window = terminal_window(&t);
        assert(!window.columns && !window.rows);
        terminal_dispose(&t);
    }
}

/* Output framing follows the local option. Transfer mode requires both directions. */
static void one_way_binary(void) {
    const unsigned char payload[] = {'\n', 255};
    const unsigned char binary[] = {'\n', 255, 255};
    const unsigned char text[] = {'\r', '\n', 255, 255};
    for (int local = 0; local <= 1; local++) {
        /* The peer sends DO for our output, WILL for its output. */
        const unsigned char request[] = {255, local ? 253 : 251, 0};
        Terminal t;
        Capture out = {0};
        assert(terminal_init(&t, TERMINAL_TELNET, capture, &out));
        for (size_t j = 0; j < sizeof(request); j++) {
            assert(terminal_receive(&t, request[j], 0) == 0);
            assert(!terminal_binary_ready(&t));
        }

        out.size = 0;
        assert(terminal_write(&t, payload, sizeof(payload)));
        if (local) {
            assert(out.size == sizeof(binary) && !memcmp(out.data, binary, sizeof(binary)));
        } else {
            assert(out.size == sizeof(text) && !memcmp(out.data, text, sizeof(text)));
        }

        terminal_set_binary(&t, 1);
        out.size = 0;
        assert(!terminal_write(&t, payload, sizeof(payload)) && !out.size);
        unsigned char byte = 42;
        assert(terminal_binary_receive(&t, '~', &byte) == -1 && byte == 42);
        terminal_dispose(&t);
    }
}

/* A command, its line ending and the first frame may share one input buffer. */
static void binary_handoff(void) {
    Terminal t;
    Capture out = {0};
    assert(terminal_init(&t, TERMINAL_TELNET, capture, &out));
    const unsigned char negotiate[] = {255, 253, 0, 255, 251, 0};
    for (size_t i = 0; i < sizeof(negotiate); i++) {
        assert(terminal_receive(&t, negotiate[i], 0) == 0);
    }
    assert(terminal_binary_ready(&t));
    for (int i = 0; i < 2; i++) {
        assert(terminal_receive(&t, 'x', 0) == 0);
        assert(terminal_receive(&t, '\r', 0) == TERMINAL_LINE);
        terminal_clear(&t);
        terminal_set_binary(&t, 1);
        unsigned char byte = 0;
        assert(!terminal_binary_receive(&t, i ? '\n' : 0, &byte));
        assert(terminal_binary_receive(&t, '~', &byte) == 1 && byte == '~');
        assert(terminal_binary_receive(&t, 0, &byte) == 1 && byte == 0);
        assert(!terminal_binary_receive(&t, 255, &byte));
        assert(terminal_binary_receive(&t, 255, &byte) == 1 && byte == 255);
        terminal_set_binary(&t, 0);
        const char *suffix = "PING";
        for (size_t j = 0; suffix[j]; j++) {
            assert(!terminal_receive(&t, (unsigned char)suffix[j], 0));
        }
        assert(terminal_receive(&t, '\r', 0) == TERMINAL_LINE);
        assert(t.size == 4 && !memcmp(t.line, suffix, t.size));
        terminal_clear(&t);
        assert(!terminal_receive(&t, '\n', 0));
    }
    terminal_set_binary(&t, 1);
    unsigned char byte;
    /* Door and transfer output share the Telnet byte sink. Only IAC doubles. */
    const unsigned char data[] = {29, 0, 255, 13, 10, 255};
    const unsigned char wire[] = {29, 0, 255, 255, 13, 10, 255, 255};
    out.size = 0;
    assert(terminal_write(&t, data, sizeof(data)));
    assert(out.size == sizeof(wire) && !memcmp(out.data, wire, sizeof(wire)));
    /* A size of 29 is control data, not the Door escape byte. */
    const unsigned char resize[] = {255, 251, 31, 255, 250, 31, 0, 29, 0, 29, 255, 240};
    for (size_t i = 0; i < sizeof(resize); i++) {
        assert(!terminal_binary_receive(&t, resize[i], &byte));
    }
    TerminalWindow window = terminal_window(&t);
    assert(window.columns == 29 && window.rows == 29);
    assert(terminal_binary_receive(&t, 29, &byte) == 1 && byte == 29);
    assert(!terminal_binary_receive(&t, 255, &byte));
    assert(!terminal_binary_receive(&t, 252, &byte));
    assert(terminal_binary_receive(&t, 0, &byte) < 0);
    terminal_dispose(&t);
}

/* The caller discards the entire batch on interruption. Never echo or
 * decode bytes following the first character, key, or completed line. */
static void interrupt_input(void) {
    Terminal t;
    Capture out = {0};
    assert(terminal_init(&t, TERMINAL_PLAIN, capture, &out));
    const unsigned char cursor[] = {27, '[', 'A'};
    const unsigned char text[] = {'x', 'y', '\n'};
    assert(!terminal_receive_interrupt(&t, cursor, sizeof(cursor)));
    assert(terminal_receive_interrupt(&t, text, sizeof(text)) == 1);
    assert(t.size == 1 && t.line[0] == 'x' && out.size == 1);
    terminal_clear(&t);
    const unsigned char end[] = {'\r', 'z'};
    assert(terminal_receive_interrupt(&t, end, sizeof(end)) == 1);
    assert(!t.size && out.size == 3);
    terminal_clear(&t);
    t.keys = 1;
    const unsigned char key[] = {'\n', 'k', 'q'};
    assert(terminal_receive_interrupt(&t, key, sizeof(key)) == 1 && t.key == 'k');
    t.keys = 0;
    terminal_set_text_encoding(&t, 1);
    if (terminal_charset_set(&t.charset, CHARSET_CP932)) {
        const unsigned char split[] = {0x82, 0xa0, 'x'};
        assert(!terminal_receive_interrupt(&t, split, 1));
        assert(terminal_receive_interrupt(&t, split + 1, 2) == 1);
        assert(t.size == 3 && !memcmp(t.line, "\xe3\x81\x82", 3));
        terminal_clear(&t);
        assert(!terminal_receive_interrupt(&t, split, 1));
        assert(terminal_receive_interrupt(&t, end, sizeof(end)) == 1 && !t.size);
    }
    terminal_dispose(&t);

    assert(terminal_init(&t, TERMINAL_TELNET, capture, &out));
    const unsigned char naws[] = {255, 251, 31, 255, 250, 31, 0, 80, 0, 24, 255, 240};
    assert(!terminal_receive_interrupt(&t, naws, sizeof(naws)));
    assert(t.telnet.width == 80 && t.telnet.height == 24);
    terminal_dispose(&t);

    assert(terminal_init(&t, TERMINAL_RAW, capture, &out));
    const unsigned char invalid[] = {0, 'x'};
    assert(terminal_receive_interrupt(&t, invalid, sizeof(invalid)) < 0 && !t.size);
    terminal_dispose(&t);
}

static void input_boundaries(void) {
    Terminal t;
    Capture out = {0};
    assert(terminal_init(&t, TERMINAL_RAW, capture, &out));
    const unsigned char raw[] = {3, 8, 21, 27, '[', 'A', 255};
    for (size_t i = 0; i < sizeof(raw); i++) {
        assert(!terminal_receive(&t, raw[i], 0));
    }
    assert(!terminal_receive(&t, '\r', 0));
    assert(terminal_receive(&t, '\n', 0) == TERMINAL_LINE);
    assert(t.size == sizeof(raw) && !memcmp(t.line, raw, t.size) && !out.size);
    terminal_clear(&t);
    assert(terminal_receive(&t, 0, 0) < 0);
    terminal_dispose(&t);

    assert(terminal_init(&t, TERMINAL_PLAIN, capture, &out));
    t.uppercase = 1;
    assert(!terminal_receive(&t, 'x', 0));
    assert(!terminal_receive(&t, 'y', 1));
    assert(t.size == 2 && !memcmp(t.line, "Xy", 2));
    assert(!terminal_receive(&t, 21, 1) && !t.size && !t.line[0] && !t.line[1]);
    assert(terminal_receive(&t, '\r', 1) == TERMINAL_LINE);
    assert(out.size == 3 && !memcmp(out.data, "X\r\n", 3));
    terminal_clear(&t);
    t.keys = 1;
    assert(!terminal_receive(&t, '\n', 0));
    assert(!terminal_receive(&t, 27, 0));
    assert(!terminal_receive(&t, '[', 0));
    for (unsigned i = 0; i < 30; i++) {
        assert(!terminal_receive(&t, '0', 0));
    }
    assert(!terminal_receive(&t, 'A', 0));
    assert(terminal_receive(&t, 'q', 0) == TERMINAL_KEY && t.key == 'q');
    assert(!terminal_receive(&t, 27, 0));
    assert(!terminal_receive(&t, '[', 0));
    for (unsigned i = 0; i < 31; i++) {
        assert(!terminal_receive(&t, '0', 0));
    }
    assert(terminal_receive(&t, 'A', 0) < 0);
    terminal_dispose(&t);

    assert(terminal_init(&t, TERMINAL_TELNET, capture, &out));
    assert(!terminal_receive(&t, 'a', 1));
    assert(!terminal_receive(&t, 255, 1));
    assert(!terminal_receive(&t, 247, 1) && !t.size);
    t.keys = 1;
    assert(!terminal_receive(&t, 255, 0));
    assert(terminal_receive(&t, 247, 0) == TERMINAL_KEY && t.key == 8);
    terminal_dispose(&t);
}

/* Backspace edits a single code point, even for combining marks. */
static void check_erase(const char *text, size_t cells) {
    Terminal t;
    Capture out = {0};
    assert(terminal_init(&t, TERMINAL_PLAIN, capture, &out));
    for (int secret = 0; secret < 2; secret++) {
        out.size = 0;
        assert(!terminal_receive(&t, 'a', secret));
        for (size_t i = 0; text[i]; i++) {
            assert(!terminal_receive(&t, (unsigned char)text[i], secret));
        }
        assert(t.size == 1 + strlen(text));
        assert(out.size == (secret ? 0 : t.size));
        out.size = 0;
        assert(!terminal_receive(&t, 8, secret));
        assert(t.size == 1 && t.line[0] == 'a' && !t.line[1]);
        assert(out.size == (secret ? 0 : cells * 3));
        assert(!memcmp(out.data, "\b \b\b \b", out.size));
        terminal_clear(&t);
    }
    terminal_dispose(&t);
}

static void erase_widths(void) {
    check_erase("Z", 1);
    check_erase("あ", 2);
    check_erase("\xcc\x81", 1);         /* U+0301 */
    check_erase("\xe2\x8c\xa9", 1);     /* U+2329 */
    check_erase("\xef\xbf\xa5", 1);     /* U+FFE5 */
    check_erase("\xf0\x9f\x98\x80", 2); /* U+1F600 */
    check_erase("\xf0\x9f\xac\x80", 1); /* U+1FB00 */
    check_erase("\xf0\xa0\x80\x80", 2); /* U+20000 */
}

/* A failed selection must leave any in-flight character and the codec intact. */
static void probe_codecs(void) {
    TerminalCharset live = {0};
    char expected[128] = "", actual[128];
    const char *names[] = {"UTF-8", "CP932", "Shift_JIS", "EUC-JP"};
    assert(sizeof(names) / sizeof(*names) == CHARSET_COUNT);
    for (unsigned i = 0; i < CHARSET_COUNT; i++) {
        TerminalEncoding encoding = (TerminalEncoding)i;
        assert(!strcmp(terminal_encoding_name(encoding), names[i]));
        if (!terminal_charset_set(&live, encoding)) {
            continue;
        }
        size_t used = strlen(expected);
        int length =
            snprintf(expected + used, sizeof(expected) - used, "%s%s", i ? " " : "", names[i]);
        assert(length > 0 && (size_t)length < sizeof(expected) - used);
        unsigned char data[8];
        if (i) {
            assert(terminal_charset_byte(&live, i == CHARSET_EUC_JP ? 0xa4 : 0x82, data) == 0);
        }
        assert(terminal_charset_list(actual, sizeof(actual)));
        assert(!terminal_charset_set(&live, CHARSET_UNSET));
        assert(!terminal_charset_set(&live, CHARSET_COUNT));
        assert(live.encoding == encoding);
        if (i) {
            assert(terminal_charset_byte(&live, i == CHARSET_EUC_JP ? 0xa2 : 0xa0, data) == 3);
            assert(!memcmp(data, "\xe3\x81\x82", 3));
        }
    }
    terminal_charset_close(&live);
    size_t size = strlen(expected) + 1;
    assert(terminal_charset_list(actual, size) && !strcmp(actual, expected));
    assert(!terminal_charset_list(actual, size - 1) && !*actual);
    assert(!terminal_charset_list(actual, 1) && !*actual);
    assert(!terminal_charset_list(NULL, 0));
}

static void encoding_names(void) {
    TerminalEncoding encoding;
    assert(terminal_encoding_parse("shift_jis", &encoding) && encoding == CHARSET_SHIFT_JIS);
    assert(!terminal_encoding_parse("CP932//IGNORE", &encoding));
    assert(!terminal_encoding_parse("ISO-2022-JP", &encoding));
}

static void japanese_codecs(Terminal *term, Capture *capture_out) {
    const TerminalEncoding japanese[] = {CHARSET_CP932, CHARSET_SHIFT_JIS, CHARSET_EUC_JP};
    const unsigned char input[][2] = {{0x82, 0xa0}, {0x82, 0xa0}, {0xa4, 0xa2}};
    unsigned available = 0;
    for (size_t i = 0; i < sizeof(japanese) / sizeof(japanese[0]); i++) {
        if (!terminal_charset_set(&term->charset, japanese[i])) {
            printf("Unavailable iconv codec: %s\n", terminal_encoding_name(japanese[i]));
            continue;
        }
        available++;
        /* Replacement consumes the incomplete character but keeps the next ASCII byte. */
        const unsigned char broken[] = {0xf0, 0x90, 0x80, 'A'};
        const unsigned char *cursor = broken;
        size_t left = sizeof(broken);
        unsigned char encoded[8];
        assert(terminal_charset_print(&term->charset, &cursor, &left, encoded) == 1);
        assert(encoded[0] == '?' && left == 1 && cursor == broken + 3);
        assert(terminal_receive(term, input[i][0], 0) == 0 && capture_out->size == 0);
        assert(terminal_receive(term, input[i][1], 0) == 0);
        assert(capture_out->size == 2 && !memcmp(capture_out->data, input[i], 2));
        assert(term->size == 3 && !memcmp(term->line, "\xe3\x81\x82", 3));
        assert(terminal_receive(term, 127, 0) == 0 && !term->size && capture_out->size == 8);
        assert(terminal_receive(term, input[i][0], 1) == 0);
        assert(terminal_receive(term, '\n', 1) == TERMINAL_ENCODING_ERROR && !term->size &&
               capture_out->size == 10);
        assert(terminal_receive(term, input[i][0], 1) == 0);
        assert(terminal_receive(term, input[i][1], 1) == 0 && capture_out->size == 10);
        terminal_clear(term);
        capture_out->size = 0;
        static const unsigned char screen[] = "\x1b[31m\xe3\x81\x82\xf0\x9f\x99\x82\x1b[0m";
        assert(terminal_write_text(term, screen, sizeof(screen) - 1));
        assert(capture_out->size == 12 && !memcmp(capture_out->data, "\x1b[31m", 5) &&
               !memcmp(capture_out->data + 5, input[i], 2) &&
               !memcmp(capture_out->data + 7, "?\x1b[0m", 5));
        capture_out->size = 0;
    }
    if (getenv("LINER_NOTES_REQUIRE_CHARSETS")) {
        assert(available == 3);
    }
}

static void cp932_binary_switch(Terminal *term, Capture *capture_out) {
    if (terminal_charset_set(&term->charset, CHARSET_CP932)) {
        term->uppercase = 1;
        assert(terminal_receive(term, 0x83, 1) == 0);
        assert(terminal_receive(term, 0x61, 1) == 0);
        assert(term->size == 3 && !memcmp(term->line, "\xe3\x83\x82", 3));
        terminal_clear(term);
        assert(terminal_receive(term, 0x87, 1) == 0);
        assert(terminal_receive(term, 0x40, 1) == 0);
        assert(term->size == 3 && !memcmp(term->line, "\xe2\x91\xa0", 3));
        terminal_clear(term);
        assert(terminal_receive(term, 0x82, 1) == 0);
        assert(terminal_receive(term, 0x20, 1) == 0);
        assert(terminal_receive(term, 'X', 1) == 0 && !term->size);
        assert(terminal_receive(term, '\n', 1) == TERMINAL_ENCODING_ERROR);
        assert(terminal_receive(term, 0x82, 1) == 0);
        assert(terminal_receive(term, 0, 1) == 0);
        assert(terminal_receive(term, 0xa0, 1) == 0);
        assert(terminal_receive(term, '\n', 1) == TERMINAL_ENCODING_ERROR);
        capture_out->size = 0;
        const unsigned char opaque[] = {0xff, 0x87, 0x40, 0, 0x18};
        assert(terminal_receive(term, 0x82, 1) == 0);
        terminal_set_binary(term, 1);
        assert(!term->charset.used && terminal_write_text(term, opaque, sizeof(opaque)));
        assert(capture_out->size == sizeof(opaque) &&
               !memcmp(capture_out->data, opaque, sizeof(opaque)));
        for (size_t i = 0; i < sizeof(opaque); i++) {
            unsigned char byte = 0;
            assert(terminal_binary_receive(term, opaque[i], &byte) == 1 && byte == opaque[i]);
        }
        terminal_set_binary(term, 0);
        terminal_set_text_encoding(term, 0);
        capture_out->size = 0;
        assert(terminal_write_text(term, opaque, sizeof(opaque)));
        assert(capture_out->size == sizeof(opaque) &&
               !memcmp(capture_out->data, opaque, sizeof(opaque)));
    }
}

int main(void) {
    probe_codecs();
    erase_widths();
    input_boundaries();
    interrupt_input();
    prompt_negotiation();
    one_way_binary();
    binary_handoff();
    encoding_names();

    Terminal t;
    Capture out = {0};
    assert(terminal_init(&t, TERMINAL_PLAIN, capture, &out));
    terminal_set_text_encoding(&t, 1);
    japanese_codecs(&t, &out);

    cp932_binary_switch(&t, &out);
    terminal_dispose(&t);
    puts("PASS: terminal codec framing, editing, substitution, ANSI and byte transport");
    return 0;
}
