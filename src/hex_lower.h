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

/** Decode two available digits, returning 0..255 or -1 on a noncanonical digit. */
static inline int hex_lower_decode_byte(const char *pair) {
    int byte = 0;
    for (size_t i = 0; i < 2; i++) {
        int digit = (unsigned char)pair[i];
        if (digit >= '0' && digit <= '9') {
            digit -= '0';
        } else if (digit >= 'a' && digit <= 'f') {
            digit = digit - 'a' + 10;
        } else {
            return -1;
        }
        byte = byte * 16 + digit;
    }
    return byte;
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
