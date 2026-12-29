/**
 * @file decimal_input.h
 * @brief Parse unsigned ASCII decimals without interpreting delimiters or command state.
 */
#ifndef LINER_DECIMAL_INPUT_H
#define LINER_DECIMAL_INPUT_H

#include "content_limits.h"
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Read a nonempty run of digits, including any leading zeroes.
 * @param text Borrowed NUL-terminated input at the first expected digit.
 * @param minimum Smallest accepted value, inclusive.
 * @param maximum Largest accepted value, inclusive.
 * @param[out] out Receives the value only on success.
 * @return Borrowed pointer to the first non-digit, or NULL for absent or out-of-range digits.
 */
static inline const char *decimal_prefix64(const char *text, uint64_t minimum, uint64_t maximum,
                                           uint64_t *out) {
    if (*text < '0' || *text > '9') {
        return NULL;
    }
    uint64_t value = 0;
    do {
        unsigned digit = (unsigned)(*text - '0');
        if (value > maximum / 10 || (value == maximum / 10 && digit > maximum % 10)) {
            return NULL;
        }
        value = value * 10 + digit;
        text++;
    } while (*text >= '0' && *text <= '9');
    if (value < minimum) {
        return NULL;
    }
    *out = value;
    return text;
}

/** Keep the command and cursor API narrow. Check the inclusive upper bound
 * before converting or publishing the parsed value. */
static inline const char *decimal_prefix(const char *text, uint32_t minimum, uint32_t maximum,
                                         uint32_t *out) {
    uint64_t value;
    const char *end = decimal_prefix64(text, minimum, maximum, &value);
    if (end) {
        *out = (uint32_t)value;
    }
    return end;
}

/**
 * @brief Require a complete unsigned 32-bit field with no suffix.
 * @param text Borrowed NUL-terminated input.
 * @param minimum Smallest accepted value, inclusive.
 * @param maximum Largest accepted value, inclusive.
 * @param[out] out Receives the value only after the entire field is validated.
 * @return 1 on success, 0 on invalid input.
 */
static inline int decimal_bounded_field(const char *text, uint32_t minimum, uint32_t maximum,
                                        uint32_t *out) {
    uint32_t value;
    const char *end = decimal_prefix(text, minimum, maximum, &value);
    if (!end || *end) {
        return 0;
    }
    *out = value;
    return 1;
}

/**
 * @brief Require a complete unsigned 32-bit field with no suffix.
 * @param text Borrowed NUL-terminated input.
 * @param minimum Smallest accepted value, inclusive.
 * @param[out] out Receives the value only after the entire field is validated.
 * @return 1 on success, 0 on invalid input.
 */
static inline int decimal_field(const char *text, uint32_t minimum, uint32_t *out) {
    return decimal_bounded_field(text, minimum, UINT32_MAX, out);
}

/**
 * @brief Read a positive command number, allowing the reserved end cursor.
 * @param text Borrowed NUL-terminated input.
 * @param[out] out Receives the number only on success.
 * @param[out] rest Receives the borrowed suffix only on success.
 * @return 1 on success, 0 on invalid input. Callers still validate IDs and separators.
 */
static inline int decimal_content_prefix(const char *text, uint32_t *out, const char **rest) {
    const char *end = decimal_prefix(text, 1, CONTENT_ID_MAX + 1u, out);
    if (!end) {
        return 0;
    }
    *rest = end;
    return 1;
}

#endif
