#include "terminal_charset.h"
#include "command_word.h"
#include "utf8_scalar.h"
#include <string.h>
#include <openssl/crypto.h>

#if defined(__FreeBSD__) && !defined(LINER_ICONV)
/* Local package include flags can shadow the base header with GNU libiconv. */
#include "/usr/include/iconv.h"
#define TERMINAL_HAS_ICONV 1
#elif !defined(__OpenBSD__) || defined(LINER_ICONV)
#include <iconv.h>
#define TERMINAL_HAS_ICONV 1
#endif

static const char *const names[CHARSET_COUNT] = {"UTF-8", "CP932", "Shift_JIS", "EUC-JP"};

const char *terminal_encoding_name(TerminalEncoding encoding) {
    return terminal_encoding_valid(encoding) ? names[encoding] : NULL;
}

int terminal_encoding_parse(const char *name, TerminalEncoding *encoding) {
    size_t length = strlen(name);
    for (unsigned i = 0; i < CHARSET_COUNT; i++) {
        if (command_match_name(name, length, names[i]) == COMMAND_NAME_EXACT) {
            *encoding = (TerminalEncoding)i;
            return 1;
        }
    }
    return 0;
}

void terminal_charset_reset(TerminalCharset *charset) {
    OPENSSL_cleanse(charset->pending, sizeof(charset->pending));
    charset->used = charset->needed = 0;
    charset->rejected = 0;
}

void terminal_charset_close(TerminalCharset *charset) {
#ifdef TERMINAL_HAS_ICONV
    if (charset->encoding != CHARSET_UTF8) {
        iconv_close(charset->input);
        iconv_close(charset->output);
    }
#endif
    charset->encoding = CHARSET_UTF8;
    terminal_charset_reset(charset);
}

static size_t convert(void *, const unsigned char *, size_t, unsigned char out[8]);

#ifdef TERMINAL_HAS_ICONV
/* Some iconv tables alias CP932 to Shift_JIS. Require a Windows extension
 * in both directions before advertising CP932. */
static int supports_cp932(iconv_t input, iconv_t output) {
    static const unsigned char windows[] = {0x87, 0x40};
    static const unsigned char utf8[] = {0xe2, 0x91, 0xa0};
    unsigned char bytes[8];
    return convert(input, windows, sizeof(windows), bytes) == sizeof(utf8) &&
           !memcmp(bytes, utf8, sizeof(utf8)) &&
           convert(output, utf8, sizeof(utf8), bytes) == sizeof(windows) &&
           !memcmp(bytes, windows, sizeof(windows));
}

/* Hand off both descriptors together. The live decoder may hold a partial character. */
static int open_converters(TerminalCharset *next, TerminalEncoding encoding, const char *name) {
    iconv_t input = iconv_open("UTF-8", name);
    if (input == (iconv_t)-1) {
        return 0;
    }
    iconv_t output = iconv_open(name, "UTF-8");
    if (output == (iconv_t)-1) {
        iconv_close(input);
        return 0;
    }
    if (encoding == CHARSET_CP932 && !supports_cp932(input, output)) {
        iconv_close(input);
        iconv_close(output);
        return 0;
    }
    *next = (TerminalCharset){.encoding = encoding, .input = input, .output = output};
    return 1;
}
#endif

int terminal_charset_set(TerminalCharset *charset, TerminalEncoding encoding) {
    const char *name = terminal_encoding_name(encoding);
    if (!name) {
        return 0;
    }
    if (encoding == charset->encoding) {
        return 1;
    }
    if (encoding == CHARSET_UTF8) {
        terminal_charset_close(charset);
        return 1;
    }

#ifdef TERMINAL_HAS_ICONV
    TerminalCharset next;
    if (!open_converters(&next, encoding, name)) {
        return 0;
    }
    terminal_charset_close(charset);
    *charset = next;
    return 1;
#else
    return 0;
#endif
}

int terminal_charset_list(char *out, size_t capacity) {
    TerminalCharset probe = {0};
    size_t used = 0;
    if (!capacity) {
        return 0;
    }
    for (unsigned i = 0; i < CHARSET_COUNT; i++) {
        if (!terminal_charset_set(&probe, (TerminalEncoding)i)) {
            continue;
        }
        size_t length = strlen(names[i]);
        size_t separator = used != 0;
        if (length + separator >= capacity - used) {
            terminal_charset_close(&probe);
            out[0] = 0;
            return 0;
        }
        if (separator) {
            out[used++] = ' ';
        }
        memcpy(out + used, names[i], length);
        used += length;
    }
    terminal_charset_close(&probe);
    out[used] = 0;
    return 1;
}

static size_t convert(void *descriptor, const unsigned char *bytes, size_t size,
                      unsigned char out[8]) {
#ifdef TERMINAL_HAS_ICONV
    /* Native iconv headers disagree about the const qualifier on input. */
    typedef size_t (*ConstIconv)(iconv_t, const char **, size_t *, char **, size_t *);
    const char *source = (const char *)bytes;
    char *mutable_source = (char *)bytes;
    char *end = (char *)out;
    size_t left = 8;
    size_t result =
        iconv((iconv_t)descriptor, _Generic(&iconv, ConstIconv: &source, default: &mutable_source),
              &size, &end, &left);
    return result == 0 && size == 0 ? 8 - left : 0;
#else
    (void)descriptor;
    (void)bytes;
    (void)size;
    (void)out;
    return 0;
#endif
}

static unsigned sequence_size(TerminalEncoding encoding, unsigned char byte) {
    if (encoding == CHARSET_EUC_JP) {
        if (byte == 0x8f) {
            return 3;
        }
        if (byte == 0x8e || (byte >= 0xa1 && byte <= 0xfe)) {
            return 2;
        }
        return 0;
    }
    if (byte >= 0xa1 && byte <= 0xdf) {
        return 1;
    }
    if ((byte >= 0x81 && byte <= 0x9f) ||
        (byte >= 0xe0 && byte <= (encoding == CHARSET_CP932 ? 0xfc : 0xef))) {
        return 2;
    }
    return 0;
}

static int continuation(const TerminalCharset *charset, unsigned char byte) {
    if (charset->encoding == CHARSET_EUC_JP) {
        return byte >= 0xa1 && byte <= (charset->pending[0] == 0x8e ? 0xdf : 0xfe);
    }
    return byte >= 0x40 && byte <= 0xfc && byte != 0x7f;
}

int terminal_charset_byte(TerminalCharset *charset, unsigned char byte, unsigned char out[8]) {
    if (!charset->used) {
        if (byte < 128) {
            out[0] = byte;
            return 1;
        }
        charset->needed = sequence_size(charset->encoding, byte);
        if (!charset->needed) {
            return -1;
        }
    } else if (!continuation(charset, byte)) {
        return -1;
    }
    charset->pending[charset->used++] = byte;
    if (charset->used < charset->needed) {
        return 0;
    }

    size_t length = convert(charset->input, charset->pending, charset->used, out);
    terminal_charset_reset(charset);
    /* Some implementations substitute for unmapped input. No substituted
     * byte may reach the command, credential or application input pipeline. */
    if (length < 2 || (length == 3 && !memcmp(out, "\xef\xbf\xbd", 3))) {
        return -1;
    }
    return (int)length;
}

size_t terminal_charset_print(TerminalCharset *charset, const unsigned char **data, size_t *size,
                              unsigned char out[8]) {
    const unsigned char *p = *data;
    /* A broken sequence consumes its continuation bytes as one replacement.
     * Never consume the first byte of the next character. */
    unsigned expected = utf8_sequence_length(p[0]);
    unsigned length = 1;
    while (length < expected && length < *size && (p[length] & 0xc0) == 0x80) {
        length++;
    }
    size_t written = 0;
    if (length == expected && expected > 1) {
        written = convert(charset->output, p, length, out);
    }
    *data += length;
    *size -= length;
    if (!written) {
        out[0] = '?';
        return 1;
    }
    return written;
}
