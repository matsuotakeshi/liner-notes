#include "menu.h"
#include "utf8_plain.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>

static char menus[LANGUAGE_COUNT][8192];
static const char *const section_names[] = {
    [MENU_SECTION_BOARD] = "board",       [MENU_SECTION_READER] = "reader",
    [MENU_SECTION_SETTINGS] = "settings", [MENU_SECTION_PROFILE] = "profile",
    [MENU_SECTION_ADMIN] = "admin",       [MENU_SECTION_SIGOP] = "sigop",
};
enum { SECTION_COUNT = sizeof(section_names) / sizeof(*section_names) };
static char sections[LANGUAGE_COUNT][SECTION_COUNT][8192];
const char *menu_section_text(Language language, unsigned section) {
    return language >= 0 && language < LANGUAGE_COUNT && section < SECTION_COUNT &&
                   sections[language][section][0]
               ? sections[language][section]
               : NULL;
}
const char *menu_text(Language language) {
    return language >= 0 && language < LANGUAGE_COUNT && menus[language][0] ? menus[language]
                                                                            : NULL;
}

/* Both an input line break and the implicit final break need room for
 * CRLF followed by the document terminator. */
static int append_line_break(char *out, size_t maximum, size_t *used) {
    if (*used >= maximum || maximum - *used <= 2) {
        return 0;
    }
    out[*used] = '\r';
    out[*used + 1] = '\n';
    *used += 2;
    return 1;
}

static int normalize(const unsigned char *input, size_t size, char *out, size_t maximum) {
    size_t i = 0;
    size_t n = 0;
    if (size >= 3 && !memcmp(input, "\xef\xbb\xbf", 3)) {
        i = 3;
    }
    while (i < size) {
        unsigned c = input[i];
        if (c == '\r' || c == '\n') {
            if (!append_line_break(out, maximum, &n)) {
                return 0;
            }
            i++;
            if (c == '\r' && i < size && input[i] == '\n') {
                i++;
            }
            continue;
        }
        unsigned cp;
        size_t length = utf8_scalar(input + i, size - i, &cp);
        if (!length || !utf8_plain_character(cp, UTF8_MULTILINE) || n + length >= maximum) {
            return 0;
        }
        memcpy(out + n, input + i, length);
        n += length;
        i += length;
    }
    if (!n) {
        return 0;
    }
    if (out[n - 1] != '\n' && !append_line_break(out, maximum, &n)) {
        return 0;
    }
    out[n] = 0;
    return 1;
}

typedef enum {
    DOCUMENT_NONEMPTY,
    DOCUMENT_ALLOW_EMPTY,
    DOCUMENT_LEGACY_BANNER,
    DOCUMENT_LEGACY_LOGIN
} DocumentPolicy;

/** Read and close one station file. The caller clears out and reserves one extra input byte.
 * Only the historical banner and login loaders ignore close errors on a successful read.
 * A login file with just a BOM is invalid, even though a zero-byte file is allowed. */
static int read_document(FILE *file, unsigned char *input, size_t capacity, char *out,
                         size_t maximum, DocumentPolicy policy) {
    size_t size = fread(input, 1, capacity, file);
    int bad = ferror(file);
    int close_failed = fclose(file);
    if (bad || size == capacity) {
        return 0;
    }
    if (close_failed && policy != DOCUMENT_LEGACY_BANNER && policy != DOCUMENT_LEGACY_LOGIN) {
        return 0;
    }
    if (!size) {
        return policy != DOCUMENT_NONEMPTY;
    }
    if (size == 3 && !memcmp(input, "\xef\xbb\xbf", 3)) {
        return policy == DOCUMENT_ALLOW_EMPTY || policy == DOCUMENT_LEGACY_BANNER;
    }
    return normalize(input, size, out, maximum);
}

/* An absent station file selects the caller's fallback. A present but
 * empty file may instead suppress it. Record presence at open time, even
 * if a later read fails, as required by banner and goodbye handling. */
static int load_optional_document(const char *path, char *out, size_t maximum,
                                  DocumentPolicy policy, int *present) {
    FILE *file = fopen(path, "rb");
    if (present) {
        *present = file != NULL;
    }
    if (!file) {
        return errno == ENOENT;
    }
    unsigned char input[4097];
    return read_document(file, input, sizeof(input), out, maximum, policy);
}

static int load_section(const char *directory, Language language, unsigned part) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/%s-%s.txt", directory, section_names[part],
                     language_code(language));
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    FILE *file = fopen(path, "rb");
    if (!file && errno == ENOENT && strcmp(directory, "menus")) {
        n = snprintf(path, sizeof(path), "menus/%s-%s.txt", section_names[part],
                     language_code(language));
        if (n < 0 || (size_t)n >= sizeof(path)) {
            return 0;
        }
        file = fopen(path, "rb");
    }
    if (!file) {
        return errno == ENOENT;
    }
    unsigned char input[4097];
    return read_document(file, input, sizeof(input), sections[language][part],
                         sizeof(sections[language][part]), DOCUMENT_NONEMPTY);
}

int menu_load(const char *directory, int required) {
    memset(menus, 0, sizeof(menus));
    memset(sections, 0, sizeof(sections));
    for (int language = 0; language < LANGUAGE_COUNT; language++) {
        char path[4096];
        int n =
            snprintf(path, sizeof(path), "%s/%s.txt", directory, language_code((Language)language));
        if (n < 0 || (size_t)n >= sizeof(path)) {
            return 0;
        }
        FILE *f = fopen(path, "rb");
        if (!f) {
            if (!required && errno == ENOENT) {
                continue;
            }
            fprintf(stderr, "menus: cannot read %s\n", path);
            return 0;
        }
        unsigned char input[4097];
        if (!read_document(f, input, sizeof(input), menus[language], sizeof(menus[language]),
                           DOCUMENT_NONEMPTY)) {
            fprintf(stderr,
                    "menus: invalid UTF-8, control character, empty or oversized file: %s\n", path);
            return 0;
        }
    }
    for (int language = 0; language < LANGUAGE_COUNT; language++) {
        for (unsigned part = 0; part < SECTION_COUNT; part++) {
            if (!load_section(directory, (Language)language, part)) {
                return 0;
            }
        }
    }
    return 1;
}

static char banner[8192];
static int have_banner;
const char *banner_text(void) {
    return have_banner ? banner : NULL;
}
int banner_load(const char *path) {
    banner[0] = 0;
    return load_optional_document(path, banner, sizeof(banner), DOCUMENT_LEGACY_BANNER,
                                  &have_banner);
}

static const char *help_topics[] = {
    "INDEX",       "READ",       "UNREAD",           "POST",        "DRAFT",  "SETTINGS",
    "ACCOUNT",     "ADMIN",      "CONTENT",          "PROFILE",     "FILES",  "CHAT",
    "MAIL",        "GATHER",     "LINECONF",         "SIGOP",       "EDITOR", "ADMINMEMBERS",
    "ADMINBOARDS", "ADMINFILES", "ADMINCONNECTIONS", "ADMINSTORAGE"};
enum { HELP_TOPICS = sizeof(help_topics) / sizeof(*help_topics) };
static char helps[LANGUAGE_COUNT][HELP_TOPICS][32768];
static int explicit_help;
int help_explicit(void) {
    return explicit_help;
}
const char *help_text(Language language, const char *topic) {
    if (language < 0 || language >= LANGUAGE_COUNT) {
        return NULL;
    }
    if (!*topic) {
        topic = "INDEX";
    }
    if (!strcmp(topic, "TALK")) {
        topic = "CHAT";
    }
    for (unsigned i = 0; i < HELP_TOPICS; i++) {
        if (!strcmp(topic, help_topics[i])) {
            return helps[language][i][0] ? helps[language][i] : NULL;
        }
    }
    return NULL;
}
static int load_topic(const char *directory, int required, Language language, unsigned i) {
    char path[4096];
    char topic[24];
    snprintf(topic, sizeof(topic), "%s", help_topics[i]);
    for (char *p = topic; *p; p++) {
        if (*p >= 'A' && *p <= 'Z') {
            *p += 32;
        }
    }
    int n = snprintf(path, sizeof(path), "%s/%s/%s.txt", directory, language_code(language), topic);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (errno == ENOENT && (!required || !strcmp(help_topics[i], "LINECONF"))) {
            return 1;
        }
        fprintf(stderr, "help: cannot read %s\n", path);
        return 0;
    }
    unsigned char input[16385];
    if (!read_document(file, input, sizeof(input), helps[language][i], sizeof(helps[language][i]),
                       DOCUMENT_NONEMPTY)) {
        fprintf(stderr, "help: invalid UTF-8, empty or oversized topic: %s\n", path);
        return 0;
    }
    return 1;
}

int help_load(const char *directory, int required) {
    explicit_help = required;
    memset(helps, 0, sizeof(helps));
    for (int l = 0; l < LANGUAGE_COUNT; l++) {
        for (unsigned i = 0; i < HELP_TOPICS; i++) {
            if (!load_topic(directory, required, (Language)l, i)) {
                return 0;
            }
        }
    }
    return 1;
}

static char site_messages[2][8192];
static int have_goodbye;
const char *site_text(unsigned kind) {
    return kind < 2 && (site_messages[kind][0] || (kind == 1 && have_goodbye)) ? site_messages[kind]
                                                                               : NULL;
}
int site_load(const char *info, const char *bye) {
    const char *paths[] = {info, bye};
    have_goodbye = 0;
    memset(site_messages, 0, sizeof(site_messages));
    for (unsigned i = 0; i < 2; i++) {
        if (!load_optional_document(paths[i], site_messages[i], sizeof(site_messages[i]),
                                    DOCUMENT_ALLOW_EMPTY, i == 1 ? &have_goodbye : NULL)) {
            return 0;
        }
    }
    return 1;
}

static char hourly_messages[24][8192];
const char *hourly_greeting(unsigned hour) {
    if (hour > 23) {
        return "";
    }
    for (unsigned i = 0; i < 24; i++) {
        unsigned h = (hour + 24 - i) % 24;
        if (*hourly_messages[h]) {
            return hourly_messages[h];
        }
    }
    return "";
}
static char login_messages[3][8192];
static int have_login_text[3];
const char *login_text(unsigned kind) {
    return kind < 3 && have_login_text[kind] ? login_messages[kind] : NULL;
}
int login_text_load(const char *directory) {
    memset(have_login_text, 0, sizeof(have_login_text));
    memset(login_messages, 0, sizeof(login_messages));
    memset(hourly_messages, 0, sizeof(hourly_messages));
    for (unsigned h = 0; h < 24; h++) {
        char path[4096];
        if (snprintf(path, sizeof(path), "%s/greeting-%02u.txt", directory, h) >=
            (int)sizeof(path)) {
            return 0;
        }
        if (!load_optional_document(path, hourly_messages[h], sizeof(hourly_messages[h]),
                                    DOCUMENT_ALLOW_EMPTY, NULL)) {
            return 0;
        }
    }
    const char *names[] = {"welcome.txt", "systemnews.txt", "birthday.txt"};
    for (unsigned i = 0; i < 3; i++) {
        char path[4096];
        if (snprintf(path, sizeof(path), "%s/%s", directory, names[i]) >= (int)sizeof(path)) {
            return 0;
        }
        int present;
        if (!load_optional_document(path, login_messages[i], sizeof(login_messages[i]),
                                    DOCUMENT_LEGACY_LOGIN, &present)) {
            return 0;
        }
        /* Empty birthday files historically select the default greeting. */
        have_login_text[i] = present && (i != 2 || login_messages[i][0] != 0);
    }
    return 1;
}
