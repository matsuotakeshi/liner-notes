/**
 * @file utf8_scalar.h
 * @brief Strict UTF-8 decoding shared by display and connector input.
 */
#ifndef LINER_UTF8_SCALAR_H
#define LINER_UTF8_SCALAR_H
#include <stddef.h>

/**
 * @brief Decode one scalar without imposing a control-character policy.
 * @param text Borrowed bytes, no terminator required.
 * @param size Number of readable bytes.
 * @param cp Output scalar, unchanged on failure.
 * @return Consumed bytes, or zero for an empty, incomplete or invalid sequence.
 */
static inline size_t utf8_scalar(const unsigned char *text, size_t size, unsigned *cp) {
    if (!size) {
        return 0;
    }
    unsigned first = text[0];
    if (first < 128) {
        *cp = first;
        return 1;
    }
    unsigned length = first >= 0xc2 && first <= 0xdf   ? 2
                      : first >= 0xe0 && first <= 0xef ? 3
                      : first >= 0xf0 && first <= 0xf4 ? 4
                                                       : 0;
    if (!length || length > size) {
        return 0;
    }
    unsigned value = first & ((1u << (7 - length)) - 1);
    for (unsigned i = 1; i < length; i++) {
        if ((text[i] & 0xc0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (text[i] & 63);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) {
        return 0;
    }
    *cp = value;
    return length;
}

#endif
