#include "member_fields.h"
#include "content_limits.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void field_names(void) {
    static const char *const names[] = {
        "HANDLE",  "BIO",      "LOCATION", "OCCUPATION", "INTERESTS", "WEBSITE", "CONTACT",
        "MACHINE", "BIRTHDAY", "REALNAME", "KANA",       "ADDRESS",   "PHONE",
    };
    assert(sizeof(names) / sizeof(names[0]) == PROFILE_FIELDS);
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        assert(!strcmp(profile_key(i), names[i]));
        assert(profile_field(names[i]) == (int)i);
        assert(profile_text_valid(i, ""));
    }
    assert(profile_field("handle") == -1);
    assert(profile_field("") == -1);
    /* The private edit buffer has a display name, but is not a form field. */
    assert(profile_field("BUFFER") == -1);
    assert(!strcmp(profile_key(PROFILE_BUFFER), "BUFFER"));
    assert(!strcmp(profile_key(PROFILE_BUFFER + 1), "BUFFER"));
    assert(!profile_text_valid(PROFILE_BUFFER + 1, ""));
}

static void field_limits(void) {
    static char text[CONTENT_BODY + 2];
    for (unsigned field = 0; field <= PROFILE_BUFFER; field++) {
        if (field == 8) {
            continue;
        }
        size_t size = field == PROFILE_BUFFER ? CONTENT_BODY : 320;
        if (field == 0) {
            size = 80;
        } else if (field == 1) {
            size = 8192;
        }
        memset(text, 'a', size);
        memcpy(text + size - 3, "\xe8\xaa\x9e", 4);
        assert(profile_text_valid(field, text));
        text[size] = '!';
        text[size + 1] = 0;
        assert(!profile_text_valid(field, text));
        text[size - 1] = 0;
        assert(!profile_text_valid(field, text));
    }
}

static void field_characters(void) {
    for (unsigned field = 0; field <= PROFILE_BUFFER; field++) {
        int multiline = field == 1 || field == PROFILE_BUFFER;
        assert(profile_text_valid(field, "a\tb\r\n") == multiline);
        assert(!profile_text_valid(field, "a\x1b"));
        assert(!profile_text_valid(field, "\xc2\x9f"));
        assert(!profile_text_valid(field, "\xed\xa0\x80"));
        assert(!profile_text_valid(field, "\xe0\x80\x80"));
        assert(!profile_text_valid(field, "\xf4\x90\x80\x80"));
    }
    assert(profile_text_valid(PROFILE_BUFFER, "\xf4\x8f\xbf\xbf"));
}

static void birthdays(void) {
    unsigned field = (unsigned)profile_field("BIRTHDAY");
    assert(profile_text_valid(field, ""));
    assert(!profile_text_valid(field, "1899-12-31"));
    assert(profile_text_valid(field, "1900-01-01"));
    assert(!profile_text_valid(field, "1900-02-29"));
    assert(profile_text_valid(field, "1968-02-29"));
    assert(profile_text_valid(field, "2000-02-29"));
    assert(!profile_text_valid(field, "2100-02-29"));
    assert(profile_text_valid(field, "9999-12-31"));
    assert(!profile_text_valid(field, "10000-01-01"));
    assert(!profile_text_valid(field, "2000-2-29"));
    assert(!profile_text_valid(field, "2000/02/29"));
    assert(!profile_text_valid(field, "2000-04-31"));
}

static void visibility_tokens(void) {
    static const struct {
        const char *upper;
        const char *lower;
        uint32_t mode;
    } cases[] = {
        {"PRIVATE", "private", 0},
        {"MEMBERS", "members", 1},
        {"MONTHDAY", "monthday", 2},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        uint32_t mode = UINT32_MAX;
        assert(profile_visibility_parse(cases[i].upper, PROFILE_UPPER, &mode));
        assert(mode == cases[i].mode);
        mode = UINT32_MAX;
        assert(profile_visibility_parse(cases[i].lower, PROFILE_LOWER, &mode));
        assert(mode == cases[i].mode);
        mode = UINT32_MAX;
        assert(!profile_visibility_parse(cases[i].lower, PROFILE_UPPER, &mode));
        assert(!profile_visibility_parse(cases[i].upper, PROFILE_LOWER, &mode));
        assert(mode == UINT32_MAX);
    }
    static const char *const bad[] = {
        "", "Private", "mEmbers", "MONTH", " MEMBERS", "monthday ", "private\t", "0", "all",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        uint32_t mode = UINT32_MAX;
        assert(!profile_visibility_parse(bad[i], PROFILE_UPPER, &mode));
        assert(!profile_visibility_parse(bad[i], PROFILE_LOWER, &mode));
        assert(mode == UINT32_MAX);
    }
}

static void visibility_modes(void) {
    for (unsigned field = 0; field <= PROFILE_BUFFER; field++) {
        assert(profile_visibility_valid(field, 0) == (field > 0 && field < PROFILE_FIELDS));
        assert(profile_visibility_valid(field, 1) == (field < PROFILE_FIELDS));
        assert(profile_visibility_valid(field, 2) == (field == 8));
        assert(!profile_visibility_valid(field, 3));
    }
    assert(!profile_visibility_valid(UINT32_MAX, 1));
    assert(!profile_visibility_valid(8, UINT32_MAX));
}

int main(void) {
    visibility_tokens();
    visibility_modes();
    field_names();
    field_limits();
    field_characters();
    birthdays();
    puts("PASS: member field names, byte limits, controls and Gregorian birthdays");
    return 0;
}
