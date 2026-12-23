/**
 * @file member_login.h
 * @brief Shared login spelling, account password bounds and station defaults.
 */
#ifndef LINER_MEMBER_LOGIN_H
#define LINER_MEMBER_LOGIN_H

#include <string.h>

#define MEMBER_ID_DEFAULT_PREFIX "u"
enum { MEMBER_ID_PREFIX_MAX = 24, MEMBER_ID_DEFAULT_DIGITS = 6, MEMBER_ID_MAX_DIGITS = 8 };

/** Check only the alphabet of a NUL-terminated field. The caller checks
 * length and whether an empty prefix, receipt or reply recipient is legal.
 * This does not establish identity or authorize any account operation. */
static inline int member_login_characters(const char *text) {
    return text[strspn(text, "abcdefghijklmnopqrstuvwxyz0123456789_-")] == 0;
}

/** Validate a complete, nonempty account name. Optional arguments and ID
 * allocation are separate caller decisions. The input must be terminated. */
static inline int member_login_valid(const char *name) {
    size_t n = strlen(name);
    return n && n <= 32 && member_login_characters(name);
}

/** Zero padding is a minimum width, not a cap on the assigned sequence. */
static inline int member_id_digits_valid(unsigned digits) {
    return digits >= 1 && digits <= MEMBER_ID_MAX_DIGITS;
}

/**
 * @brief Measure an account password without reading past the first excess byte.
 * @param value Borrowed C string, or NULL for an absent field.
 * @return Accepted byte count, or zero for missing, short or overlong input.
 *         This checks only the length. Never truncate an overlong password.
 */
static inline size_t member_password_bytes(const char *value) {
    if (!value) {
        return 0;
    }
    enum { MIN_PASSWORD_BYTES = 8, MAX_PASSWORD_BYTES = 128 };
    size_t bytes = 0;
    while (bytes <= MAX_PASSWORD_BYTES && value[bytes]) {
        bytes++;
    }
    return bytes >= MIN_PASSWORD_BYTES && bytes <= MAX_PASSWORD_BYTES ? bytes : 0;
}

#endif
