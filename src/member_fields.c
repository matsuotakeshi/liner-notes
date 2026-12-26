/**
 * @file member_fields.c
 * @brief Profile names and value rules shared by forms, account updates and replay.
 */
#include "member_fields.h"
#include "content_limits.h"
#include "date_filter.h"
#include "utf8_plain.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *key;
    size_t maximum;
    Utf8LineMode mode;
} ProfileField;

/* Field positions are persisted. BUFFER is stored but cannot be selected by form name. */
static const ProfileField fields[] = {
    {"HANDLE", 80, UTF8_SINGLE_LINE},     {"BIO", 8192, UTF8_MULTILINE},
    {"LOCATION", 320, UTF8_SINGLE_LINE},  {"OCCUPATION", 320, UTF8_SINGLE_LINE},
    {"INTERESTS", 320, UTF8_SINGLE_LINE}, {"WEBSITE", 320, UTF8_SINGLE_LINE},
    {"CONTACT", 320, UTF8_SINGLE_LINE},   {"MACHINE", 320, UTF8_SINGLE_LINE},
    {"BIRTHDAY", 320, UTF8_SINGLE_LINE},  {"REALNAME", 320, UTF8_SINGLE_LINE},
    {"KANA", 320, UTF8_SINGLE_LINE},      {"ADDRESS", 320, UTF8_SINGLE_LINE},
    {"PHONE", 320, UTF8_SINGLE_LINE},     {"BUFFER", CONTENT_BODY, UTF8_MULTILINE},
};

_Static_assert(PROFILE_FIELDS == PROFILE_BUFFER, "private field must follow public keys");
_Static_assert(sizeof(fields) / sizeof(fields[0]) == PROFILE_BUFFER + 1, "profile field count");

const char *profile_key(unsigned field) {
    return fields[field < PROFILE_FIELDS ? field : PROFILE_BUFFER].key;
}

int profile_field(const char *key) {
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        if (!strcmp(key, fields[i].key)) {
            return (int)i;
        }
    }
    return -1;
}

/* Map pre-1970 birthdays into the same Gregorian cycle for date_filter_utc.
 * No timestamp is stored. The original year stays in the profile. */
static int birthday_valid(const char *text, size_t size) {
    if (size != 10 || text[4] != '-') {
        return 0;
    }
    unsigned year = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }
        year = year * 10 + (unsigned)(text[i] - '0');
    }
    if (year < 1900 || year > 9999) {
        return 0;
    }
    char shifted[11];
    snprintf(shifted, 5, "%04u", 2000 + year % 400);
    memcpy(shifted + 4, text + 4, 7);
    uint64_t stamp;
    return date_filter_utc(shifted, &stamp);
}

int profile_text_valid(unsigned field, const char *text) {
    if (field > PROFILE_BUFFER) {
        return 0;
    }
    const ProfileField *rule = &fields[field];
    size_t size = strlen(text);
    if (size > rule->maximum || !utf8_plain_valid(text, size, rule->mode)) {
        return 0;
    }
    return field != PROFILE_FIELD_BIRTHDAY || !size || birthday_valid(text, size);
}

int profile_visibility_parse(const char *text, ProfileSpelling spelling, uint32_t *mode) {
    static const struct {
        const char *upper;
        const char *lower;
        uint32_t mode;
    } keywords[] = {
        {"PRIVATE", "private", 0},
        {"MEMBERS", "members", 1},
        {"MONTHDAY", "monthday", 2},
    };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(*keywords); i++) {
        if ((spelling == PROFILE_UPPER && !strcmp(text, keywords[i].upper)) ||
            (spelling == PROFILE_LOWER && !strcmp(text, keywords[i].lower))) {
            *mode = keywords[i].mode;
            return 1;
        }
    }
    return 0;
}

int profile_visibility_valid(unsigned field, unsigned mode) {
    if (field >= PROFILE_FIELDS || mode > 2) {
        return 0;
    }
    if (field == PROFILE_FIELD_HANDLE) {
        return mode == 1;
    }
    /* Month and day without the year is meaningful only for birthdays. */
    return mode != 2 || field == PROFILE_FIELD_BIRTHDAY;
}
