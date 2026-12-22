/** @file
 * @brief Lowercase hexadecimal text for fixed records and protocol fields.
 */
#ifndef LINER_HEX_LOWER_H
#define LINER_HEX_LOWER_H

#include <stddef.h>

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

#endif
