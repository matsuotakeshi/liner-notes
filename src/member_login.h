/**
 * @file member_login.h
 * @brief Shared login spelling, account password bounds and station defaults.
 */
#ifndef LINER_MEMBER_LOGIN_H
#define LINER_MEMBER_LOGIN_H

#include <string.h>

/** Prefix for automatic login names when no override is supplied. */
#define MEMBER_ID_DEFAULT_PREFIX "u"
/** Limits on automatic login spelling, independent of account allocation. */
enum {
    MEMBER_ID_PREFIX_MAX = 24,    /**< Maximum prefix length in bytes. */
    MEMBER_ID_DEFAULT_DIGITS = 6, /**< Default minimum decimal width. */
    MEMBER_ID_MAX_DIGITS = 8      /**< Maximum configurable minimum width. */
};

/** @brief Check the alphabet of a login field without verifying identity or length.
 * @param[in] text Borrowed NUL-terminated field.
 * @return 1 for lowercase ASCII letters, digits, underscores and hyphens only, else 0.
 * An empty field passes. The caller determines whether it is optional.
 */
static inline int member_login_characters(const char *text) {
    return text[strspn(text, "abcdefghijklmnopqrstuvwxyz0123456789_-")] == 0;
}

/** @brief Check a complete login without looking up or reserving an account.
 * @param[in] name Borrowed NUL-terminated name.
 * @return 1 if the name has 1 to 32 bytes in the login alphabet, otherwise 0.
 * @see member_login_characters()
 */
static inline int member_login_valid(const char *name) {
    size_t n = strlen(name);
    return n && n <= 32 && member_login_characters(name);
}

/** @brief Validate the minimum decimal width for automatic names.
 * @param[in] digits Requested minimum decimal width. It does not cap the sequence.
 * @return 1 for a supported width, 0 if zero or above MEMBER_ID_MAX_DIGITS.
 */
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
