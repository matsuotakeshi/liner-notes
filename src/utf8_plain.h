/**
 * @file utf8_plain.h
 * @brief UTF-8 validation for complete, unformatted text fields.
 */
#ifndef LINER_UTF8_PLAIN_H
#define LINER_UTF8_PLAIN_H

#include "utf8_scalar.h"

typedef enum { UTF8_SINGLE_LINE, UTF8_MULTILINE } Utf8LineMode;

/** Check controls on an already decoded scalar. */
static inline int utf8_plain_character(unsigned cp, Utf8LineMode mode) {
    if (cp < 32) {
        return mode == UTF8_MULTILINE && (cp == '\r' || cp == '\n' || cp == '\t');
    }
    return cp < 127 || cp > 159;
}

/**
 * @brief Check a complete byte span without changing it or accepting ANSI controls.
 * @param text Borrowed input. The caller enforces field size and required values.
 * @param size Byte count excluding the terminator.
 * @param mode Multiline fields also permit CR, LF and horizontal tab.
 * @return One for empty or well-formed text without disallowed controls.
 */
static inline int utf8_plain_valid(const char *text, size_t size, Utf8LineMode mode) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (size) {
        unsigned cp;
        size_t length = utf8_scalar(cursor, size, &cp);
        if (!length || !utf8_plain_character(cp, mode)) {
            return 0;
        }
        cursor += length;
        size -= length;
    }
    return 1;
}

#endif
