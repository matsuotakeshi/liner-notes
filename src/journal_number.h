/** @file
 * @brief Exact unsigned decimal fields in canonical journal records.
 */
#ifndef LINER_JOURNAL_NUMBER_H
#define LINER_JOURNAL_NUMBER_H

#include "decimal_input.h"

/** Read one field without accepting signs, padding or optional whitespace.
 * @param[in,out] cursor Borrowed NUL-terminated input. Advance past a space
 * or stop at the terminator only after validating the whole component.
 * @param limit Inclusive upper bound.
 * @param separator Expected space or NUL.
 * @param[out] out Receives the decoded value on success only.
 * @return Zero for an invalid field, including overflow before conversion.
 */
static inline int journal_number64(const char **cursor, uint64_t limit, char separator,
                                   uint64_t *out) {
    const char *start = *cursor;
    if (*start == '0' && start[1] != separator) {
        return 0;
    }
    uint64_t value;
    const char *text = decimal_prefix64(start, 0, limit, &value);
    if (!text || *text != separator) {
        return 0;
    }
    *out = value;
    *cursor = separator ? text + 1 : text;
    return 1;
}

/** Apply the same canonical spelling to a field with a 32-bit bound.
 * The inclusive limit is checked before narrowing the value. */
static inline int journal_number32(const char **cursor, uint32_t limit, char separator,
                                   uint32_t *out) {
    uint64_t value;
    if (!journal_number64(cursor, limit, separator, &value)) {
        return 0;
    }
    *out = (uint32_t)value;
    return 1;
}

/** Read a one-based ID. A zero field must also leave the cursor untouched. */
static inline int journal_id32(const char **cursor, uint32_t limit, char separator, uint32_t *out) {
    return **cursor != '0' && journal_number32(cursor, limit, separator, out);
}

#endif
