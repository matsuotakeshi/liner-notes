#ifndef LINER_LOCALE_TAG_H
#define LINER_LOCALE_TAG_H
#include <stddef.h>
#include <string.h>

enum { LOCALE_TAG_SIZE = 24 };

static inline int locale_ascii_alpha(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static inline int locale_ascii_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static inline char locale_lower_ascii(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}
static inline char locale_upper_ascii(char c) {
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

/* BCP 47 core form: language[-Script][-REGION]. A numeric region uses
 * three digits. Extensions, variants and grandfathered tags are reserved. */
static inline int locale_tag_normalize(const char *tag, size_t length, char out[LOCALE_TAG_SIZE]) {
    if (length >= LOCALE_TAG_SIZE || length < 2) {
        return 0;
    }
    size_t pos = 0;
    while (pos < length && locale_ascii_alpha((unsigned char)tag[pos])) {
        out[pos] = locale_lower_ascii(tag[pos]);
        pos++;
    }
    if (pos < 2 || pos > 8) {
        return 0;
    }
    if (pos < length && tag[pos] == '-' && length - pos >= 5) {
        size_t n = 0;
        while (n < 4 && locale_ascii_alpha((unsigned char)tag[pos + 1 + n])) {
            n++;
        }
        if (n == 4 && (pos + 5 == length || tag[pos + 5] == '-')) {
            out[pos] = '-';
            out[pos + 1] = locale_upper_ascii(tag[pos + 1]);
            for (size_t i = 2; i <= 4; i++) {
                out[pos + i] = locale_lower_ascii(tag[pos + i]);
            }
            pos += 5;
        }
    }
    if (pos < length) {
        size_t rest = length - pos;
        if (tag[pos] != '-' || (rest != 3 && rest != 4)) {
            return 0;
        }
        out[pos] = '-';
        for (size_t i = pos + 1; i < length; i++) {
            unsigned char c = (unsigned char)tag[i];
            if (rest == 3 ? !locale_ascii_alpha(c) : !locale_ascii_digit(c)) {
                return 0;
            }
            out[i] = locale_upper_ascii(tag[i]);
        }
    }
    out[length] = 0;
    return 1;
}

static inline int locale_tag_valid(const char *tag) {
    if (!tag) {
        return 0;
    }
    char canonical[LOCALE_TAG_SIZE];
    return locale_tag_normalize(tag, strlen(tag), canonical) && !strcmp(tag, canonical);
}
#endif
