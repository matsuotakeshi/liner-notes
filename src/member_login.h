/**
 * @file member_login.h
 * @brief Login spelling and station defaults shared by the account and input layers.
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

/** Zero padding is a minimum width, not a cap on the assigned sequence. */
static inline int member_id_digits_valid(unsigned digits) {
    return digits >= 1 && digits <= MEMBER_ID_MAX_DIGITS;
}

#endif
