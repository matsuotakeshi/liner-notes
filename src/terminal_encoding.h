#ifndef TERMINAL_ENCODING_H
#define TERMINAL_ENCODING_H

/* The values 0-3 are durable member settings. Keep their assignments stable. */
typedef enum {
    CHARSET_UNSET = -1,
    CHARSET_UTF8 = 0,
    CHARSET_CP932 = 1,
    CHARSET_SHIFT_JIS = 2,
    CHARSET_EUC_JP = 3,
    CHARSET_COUNT
} TerminalEncoding;

static inline int terminal_encoding_valid(TerminalEncoding encoding) {
    return (unsigned)encoding < CHARSET_COUNT;
}

#endif
