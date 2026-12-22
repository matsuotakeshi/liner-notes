/**
 * @file utf8_scalar.h
 * @brief UTF-8 decoding and byte boundaries for borrowed text.
 */
#ifndef LINER_UTF8_SCALAR_H
#define LINER_UTF8_SCALAR_H
#include <stddef.h>
#include <string.h>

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

/**
 * @brief Fit a prefix without splitting a UTF-8 character.
 * @param text Borrowed bytes. No terminator is required.
 * @param size Number of readable bytes.
 * @param limit Maximum prefix size in bytes.
 * @return The full size if it fits. Otherwise back up over continuation
 *         bytes, possibly to zero. This does not validate the input.
 */
static inline size_t utf8_prefix_bytes(const char *text, size_t size, size_t limit) {
    if (size <= limit) {
        return size;
    }
    while (limit && ((unsigned char)text[limit] & 0xc0) == 0x80) {
        limit--;
    }
    return limit;
}

/**
 * @brief Copy one piece of a long record for a caller that must advance.
 * @param out Destination separate from text, terminated when capacity is nonzero.
 * @param capacity Buffer size including the terminator. Use at least five bytes
 *                 to fit any UTF-8 character and the terminator.
 * @param text Borrowed bytes with no embedded NUL.
 * @param size Bytes remaining in the record, excluding any terminator.
 * @return Number of bytes consumed. If no boundary fits, copy a full piece
 *         to preserve forward progress on malformed data. Validation stays
 *         with the caller. Do not use this fallback for a clipped label.
 */
static inline size_t utf8_copy_chunk(char *out, size_t capacity, const char *text, size_t size) {
    if (!capacity) {
        return 0;
    }
    size_t length = utf8_prefix_bytes(text, size, capacity - 1);
    if (!length && size) {
        length = capacity - 1;
    }
    memcpy(out, text, length);
    out[length] = 0;
    return length;
}

#endif
