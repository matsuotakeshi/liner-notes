#ifndef LINER_BOUNDED_TEXT_H
#define LINER_BOUNDED_TEXT_H

#include <stddef.h>
#include <string.h>

/** @file
 * Byte bounds for borrowed text. Callers handle encoding, visibility,
 * permission checks and the meaning of missing or empty fields.
 */

/**
 * @param[in] text Borrowed bytes through the first NUL or capacity, or NULL.
 * @param[in] capacity Maximum readable byte count, including the terminator.
 * @return Payload length, or capacity for NULL or no terminator in range.
 */
static inline size_t bounded_text_length(const char *text, size_t capacity) {
    if (!text) {
        return capacity;
    }
    size_t length = 0;
    while (length < capacity && text[length]) {
        length++;
    }
    return length;
}

/** A payload limit excludes the terminator. Read the boundary byte only
 * if the borrowed text has not ended earlier. NULL never fits. */
static inline int bounded_text_fits(const char *text, size_t maximum) {
    return text && (bounded_text_length(text, maximum) < maximum || text[maximum] == '\0');
}

/**
 * @param[out] out Caller-owned storage, disjoint from text.
 * @param[in] capacity Destination bytes including the terminator.
 * @param[in] text Borrowed as for bounded_text_length.
 * @return One after copying the whole string, including an empty one.
 *         Zero for missing or oversized text, leaving out unchanged.
 */
static inline int bounded_text_copy(char *out, size_t capacity, const char *text) {
    size_t length = bounded_text_length(text, capacity);
    if (length == capacity) {
        return 0;
    }
    memcpy(out, text, length + 1);
    return 1;
}

/* The limit excludes the terminator. Callers still decide which fields may
 * be empty and whether to validate an encoding. */
static inline int bounded_text_controls(const char *text, size_t limit, int multiline) {
    if (!text) {
        return 0;
    }
    for (size_t i = 0; text[i]; i++) {
        unsigned char byte = (unsigned char)text[i];
        if (i == limit || byte == 127) {
            return 0;
        }
        if (byte < 32 && !(multiline && (byte == '\r' || byte == '\n' || byte == '\t'))) {
            return 0;
        }
    }
    return 1;
}

/**
 * @brief Accept an empty or nonempty line without ASCII controls.
 * @param[in] text Borrowed through the first NUL or the first excess byte.
 * @param[in] limit Maximum payload bytes. High bytes count individually.
 * @return Zero for NULL, excess length, C0 or DEL. UTF-8 validation and
 *         required-field rules belong to the caller.
 */
static inline int bounded_text_line(const char *text, size_t limit) {
    return bounded_text_controls(text, limit, 0);
}

/** One column of a pipe-delimited record. Empty columns remain valid. */
static inline int bounded_text_pipe_field(const char *text, size_t limit) {
    return bounded_text_line(text, limit) && !strchr(text, '|');
}

/** Same byte limits as bounded_text_line, allowing CR, LF and horizontal tab. */
static inline int bounded_text_multiline(const char *text, size_t limit) {
    return bounded_text_controls(text, limit, 1);
}

#endif
