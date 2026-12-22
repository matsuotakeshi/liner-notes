#ifndef LINER_REPLY_TEXT_H
#define LINER_REPLY_TEXT_H

#include <stdarg.h>
#include <stdio.h>

/** Borrowed output buffer. Start with used and failed zero. After any failed
 * append the prefix is not a valid reply and the owner must discard it. */
typedef struct {
    char *text;
    size_t capacity;
    size_t used;
    int failed;
} ReplyText;

/* Match the formatter selected by the C library, including MinGW's C99 formats. */
#if defined(__MINGW_PRINTF_FORMAT)
static inline void reply_append(ReplyText *out, const char *format, ...)
    __attribute__((__format__(__MINGW_PRINTF_FORMAT, 2, 3)));
#elif defined(__GNUC__) || defined(__clang__)
static inline void reply_append(ReplyText *out, const char *format, ...)
    __attribute__((__format__(__printf__, 2, 3)));
#endif

static inline void reply_append(ReplyText *out, const char *format, ...) {
    if (out->failed) {
        return;
    }
    if (out->used >= out->capacity) {
        out->failed = 1;
        return;
    }
    size_t remaining = out->capacity - out->used;
    va_list args;
    va_start(args, format);
    int size = vsnprintf(out->text + out->used, remaining, format, args);
    va_end(args);
    if (size < 0 || (size_t)size >= remaining) {
        out->failed = 1;
        return;
    }
    out->used += (size_t)size;
}

#endif
