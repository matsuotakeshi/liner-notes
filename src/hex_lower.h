/** @file
 * @brief Lowercase hexadecimal text for fixed records and protocol fields.
 */
#ifndef LINER_HEX_LOWER_H
#define LINER_HEX_LOWER_H

#include <stddef.h>
#include <string.h>

/** Encode bytes without separators, preserving leading zeros.
 * @param out Non-overlapping storage for at least 2 * size + 1 bytes.
 * @param bytes Borrowed input, including any embedded zero bytes.
 * @param size Number of input bytes.
 * @return Characters written, excluding the trailing NUL.
 */
static inline size_t hex_lower_encode(char *out, const unsigned char *bytes, size_t size) {
    static const char digits[] = "0123456789abcdef";
    size_t used = 0;
    for (size_t i = 0; i < size; i++) {
        out[used++] = digits[bytes[i] >> 4];
        out[used++] = digits[bytes[i] & 15];
    }
    out[used] = 0;
    return used;
}

/** Return the value of a canonical digit or -1. */
static inline int hex_lower_digit(unsigned char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

/** Check exactly length available characters. Do not inspect the next frame. */
static inline int hex_lower_valid_span(const char *text, size_t length) {
    for (size_t i = 0; i < length; i++) {
        if (hex_lower_digit((unsigned char)text[i]) < 0) {
            return 0;
        }
    }
    return 1;
}

/** Check a complete NUL-terminated identifier of the required length. */
static inline int hex_lower_valid_field(const char *text, size_t length) {
    return text && strlen(text) == length && hex_lower_valid_span(text, length);
}

/** Decode two available digits, returning 0..255 or -1 on a noncanonical digit. */
static inline int hex_lower_decode_byte(const char *pair) {
    int high = hex_lower_digit((unsigned char)pair[0]);
    int low = hex_lower_digit((unsigned char)pair[1]);
    return high < 0 || low < 0 ? -1 : high * 16 + low;
}

/** Decode a fixed field, which need not end with NUL.
 * @param text Borrowed span containing length characters.
 * @param length Number of digits, excluding separators.
 * @param out Caller-owned buffer of size bytes. Ignore its contents on failure.
 * @param size Required decoded length.
 * @return One for a complete field, zero for a bad length or digit.
 */
static inline int hex_lower_decode_span(const char *text, size_t length, unsigned char *out,
                                        size_t size) {
    if (length % 2 || length / 2 != size) {
        return 0;
    }
    for (size_t i = 0; i < size; i++) {
        int byte = hex_lower_decode_byte(text + 2 * i);
        if (byte < 0) {
            return 0;
        }
        out[i] = (unsigned char)byte;
    }
    return 1;
}

/** Decode an entire NUL-terminated field with the same output contract. */
static inline int hex_lower_decode(const char *text, unsigned char *out, size_t size) {
    return hex_lower_decode_span(text, strlen(text), out, size);
}

#endif
