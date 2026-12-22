/**
 * @file utf8_scalar.h
 * @brief UTF-8 decoding and byte boundaries for borrowed text.
 */
#ifndef LINER_UTF8_SCALAR_H
#define LINER_UTF8_SCALAR_H
#include <stddef.h>
#include <string.h>

/** Expected byte count, or zero for a byte that cannot start a scalar. */
static inline unsigned utf8_sequence_length(unsigned char first) {
    return first < 128                      ? 1
           : first >= 0xc2 && first <= 0xdf ? 2
           : first >= 0xe0 && first <= 0xef ? 3
           : first >= 0xf0 && first <= 0xf4 ? 4
                                            : 0;
}

/** A complete byte sequence may still encode a forbidden value. */
typedef struct {
    unsigned length;
    unsigned value;
} Utf8Sequence;

/**
 * @brief Read one sequence without deciding how to handle invalid scalars.
 * @param text Borrowed bytes, no terminator required.
 * @param size Number of readable bytes.
 * @return Zero length for an invalid lead, bad continuation or short input.
 *         Check utf8_is_scalar before treating the value as a character.
 */
static inline Utf8Sequence utf8_read_sequence(const unsigned char *text, size_t size) {
    unsigned length = size ? utf8_sequence_length(text[0]) : 0;
    if (!length || length > size) {
        return (Utf8Sequence){0};
    }
    unsigned value = text[0];
    if (length > 1) {
        value &= (1u << (7 - length)) - 1;
    }
    for (unsigned i = 1; i < length; i++) {
        if ((text[i] & 0xc0) != 0x80) {
            return (Utf8Sequence){0};
        }
        value = (value << 6) | (text[i] & 63);
    }
    return (Utf8Sequence){length, value};
}

/** Reject missing, overlong, surrogate and out-of-range sequences.
 * The lead-byte check already excludes overlong two-byte encodings.
 */
static inline int utf8_is_scalar(Utf8Sequence sequence) {
    unsigned cp = sequence.value;
    return sequence.length && !(sequence.length == 3 && cp < 0x800) &&
           !(sequence.length == 4 && cp < 0x10000) && cp <= 0x10ffff &&
           !(cp >= 0xd800 && cp <= 0xdfff);
}

/**
 * @brief Decode one scalar without imposing a control-character policy.
 * @param text Borrowed bytes, no terminator required.
 * @param size Number of readable bytes.
 * @param cp Output scalar, unchanged on failure.
 * @return Consumed bytes, or zero for an empty, incomplete or invalid sequence.
 */
static inline size_t utf8_scalar(const unsigned char *text, size_t size, unsigned *cp) {
    Utf8Sequence sequence = utf8_read_sequence(text, size);
    if (!utf8_is_scalar(sequence)) {
        return 0;
    }
    *cp = sequence.value;
    return sequence.length;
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
