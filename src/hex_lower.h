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

/** Decode exactly two lowercase hexadecimal digits per byte.
 * @param text Borrowed NUL-terminated field without separators.
 * @param out Caller-owned buffer of size bytes. Ignore its contents on failure.
 * @param size Required decoded length.
 * @return One for a complete field, zero for a bad length or digit.
 */
static inline int hex_lower_decode(const char *text, unsigned char *out, size_t size) {
    size_t length = strlen(text);
    if (length % 2 || length / 2 != size) {
        return 0;
    }
    for (size_t i = 0; i < size; i++) {
        unsigned byte = 0;
        for (unsigned j = 0; j < 2; j++) {
            unsigned digit = (unsigned char)text[2 * i + j];
            if (digit >= '0' && digit <= '9') {
                digit -= '0';
            } else if (digit >= 'a' && digit <= 'f') {
                digit = digit - 'a' + 10;
            } else {
                return 0;
            }
            byte = byte * 16 + digit;
        }
        out[i] = (unsigned char)byte;
    }
    return 1;
}

#endif
