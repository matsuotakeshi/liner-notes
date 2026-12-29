#include "wani_bbs_input.h"
#include "decimal_input.h"
#include "command_word.h"
#include <stddef.h>
#include <string.h>

WaniCommand wani_command(char *line) {
    CommandWord token = command_word_split(line);
    return (WaniCommand){token.word, token.argument};
}

int wani_scan_input(char *args, int open_notes, WaniScanInput *out) {
    WaniScanKind kind = open_notes ? WANI_SCAN_NOTES : WANI_SCAN_FLAT;
    int subscribed = 0;
    int mode_given = 0;
    while (*args == '-') {
        WaniCommand option = wani_command(args);
        args = option.argument;
        if (!strcmp(option.word, "-f") && !subscribed) {
            subscribed = 1;
            continue;
        }
        if (!open_notes || mode_given) {
            return 0;
        }
        if (!strcmp(option.word, "-i")) {
            kind = WANI_SCAN_INDEX;
        } else if (!strcmp(option.word, "-x")) {
            kind = WANI_SCAN_FALLBACK;
        } else if (strcmp(option.word, "-s")) {
            return 0;
        }
        mode_given = 1;
    }
    if (subscribed && *args) {
        return 0;
    }
    *out = (WaniScanInput){kind, subscribed, args};
    return 1;
}

int wani_equal(const char *a, const char *b) {
    return command_match_name(a, strlen(a), b) == COMMAND_NAME_EXACT;
}

typedef struct {
    const char *key, *command;
} WaniAlias;

static const char *directory_alias(const char *word, const WaniAlias *aliases) {
    for (; aliases->key; aliases++) {
        if (wani_equal(word, aliases->key)) {
            return aliases->command;
        }
    }
    return word;
}

const char *wani_mail_alias(const char *word) {
    static const WaniAlias aliases[] = {
        {"l", "inbox"}, {"m", "send"}, {"r", "read"}, {"d", "delete"}, {NULL, NULL}};
    if (word[0] == 'K' && !word[1]) {
        return "killmail";
    }
    return directory_alias(word, aliases);
}

const char *wani_file_alias(const char *word) {
    static const WaniAlias aliases[] = {{"l", "list"}, {"r", "info"}, {"w", "put"},
                                        {"x", "get"},  {"f", "find"}, {NULL, NULL}};
    return directory_alias(word, aliases);
}

int wani_match(const char *pattern, const char *name) {
    const char *retry = NULL, *start = NULL;
    while (*name) {
        if (*pattern == '*') {
            retry = ++pattern;
            start = name;
        } else if (*pattern == '?' || command_ascii_lower((unsigned char)*pattern) ==
                                          command_ascii_lower((unsigned char)*name)) {
            pattern++;
            name++;
        } else if (retry) {
            pattern = retry;
            name = ++start;
        } else {
            return 0;
        }
    }
    while (*pattern == '*') {
        pattern++;
    }
    return !*pattern;
}

static int endpoint(const char **text, uint32_t current, uint32_t last, uint32_t *value) {
    const char *s = *text;
    if (*s == '=' || *s == '$') {
        *value = *s == '=' ? current : last;
        *text = s + 1;
        return *value != 0;
    }
    const char *end = decimal_prefix(s, 0, UINT32_MAX, value);
    if (!end) {
        return 0;
    }
    *text = end;
    return *value != 0;
}

int wani_range(const char *text, uint32_t current, uint32_t last, uint32_t *first, uint32_t *end) {
    uint32_t lo = 1, hi = last;
    if (*text != ',' && !endpoint(&text, current, last, &lo)) {
        return 0;
    }
    if (*text == ',') {
        text++;
        if (*text && !endpoint(&text, current, last, &hi)) {
            return 0;
        }
    } else {
        hi = lo;
    }
    if (*text || !hi) {
        return 0;
    }
    *first = lo;
    *end = hi;
    return 1;
}
