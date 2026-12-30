#include "classic_input.h"
#include "command_word.h"
#include <string.h>

static int word_is(const char *p, size_t n, const char *word) {
    return command_match_name(p, n, word) == COMMAND_NAME_EXACT;
}

/* Echo sees a byte span, not necessarily a terminated command. Fold the verb
 * and at most one argument, separated by exactly one literal space. */
static int uppercase_prefix(const char *line, size_t size, const char *const *words, size_t count) {
    const char *space = memchr(line, ' ', size);
    if (!space) {
        return 1;
    }
    size_t length = (size_t)(space - line);
    for (size_t i = 0; i < count; i++) {
        if (word_is(line, length, words[i])) {
            return !memchr(space + 1, ' ', size - length - 1);
        }
    }
    return 0;
}

static int text_entry(const ClassicInput *c) {
    return c->editing || c->chatting || c->gather || c->talk;
}

/* A leading slash introduces a command in free text. Two slashes
 * escape it. The line editor can also accept a bare verb. */
static int uppercase_in_text(const ClassicInput *c, const char *line, size_t size) {
    if (!size || line[0] != '/') {
        return !c->chatting && c->editing && c->line_editor && !c->editor_input &&
               !memchr(line, ' ', size);
    }
    if (size > 1 && line[1] == '/') {
        return 0;
    }
    static const char *const slash[] = {"/EDITOR", "/LANG", "/NOTIFY"};
    return uppercase_prefix(line, size, slash, sizeof(slash) / sizeof(*slash));
}

int classic_input_uppercase(const ClassicInput *c, const char *line, size_t size) {
    if (c->memo) {
        return 0;
    }
    if (c->selection) {
        return 1;
    }
    if (c->application || c->classic) {
        return 0;
    }
    if (c->secret || c->input || c->mail_input || c->paging || c->binary || c->transfer) {
        return 0;
    }
    if (text_entry(c)) {
        return uppercase_in_text(c, line, size);
    }
    static const char *const words[] = {
        "MENUMODE",  "BOARDGUEST", "LANG",      "HELP",        "PAGER",    "PREFS", "PROTOCOL",
        "EDITOR",    "MAIL",       "BATCH",     "CHAT",        "TALK",     "NOTES", "USERLOG",
        "USERTABLE", "USERSTATS",  "FILESTATS", "FILEHISTORY", "SHUTDOWN", "AUDIT", "FIND",
        "SCAN",      "NEWS",       "NOTIFY",    "DRAFT",       "BUFFER",   "CHECK"};
    return uppercase_prefix(line, size, words, sizeof(words) / sizeof(*words));
}

static char *upper_word(char *p) {
    size_t length = strcspn(p, " ");
    command_upper_bytes(p, p, length);
    p += length;
    return *p ? p + 1 : p;
}

/* Echo decides case from the prefix typed so far. For a complete line the
 * decision is constant within the verb and within its first argument.
 * Later arguments have command-specific rules. Never skip a second space. */
static void normalize_words(const ClassicInput *c, char *line, size_t size) {
    char *space = memchr(line, ' ', size);
    size_t verb = space ? (size_t)(space - line) : size;
    if (classic_input_uppercase(c, line, verb)) {
        command_upper_bytes(line, line, verb);
    }
    if (space && classic_input_uppercase(c, line, verb + 1)) {
        upper_word(space + 1);
    }
}

/* Only the field after the first argument is syntax. Keep the name,
 * path and any value following the field exactly as typed. */
static void normalize_field(char *line) {
    static const struct {
        const char *prefix;
        char separator;
    } fields[] = {
        {"FINDFROM ", ' '},         {"MEMBERPROFILE ", ' '}, {"APPLICATIONSET ", ' '},
        {"FILEBOARDOPTIONS ", '|'}, {"FILEBOARDPASS ", ' '}, {"BOARDGUEST ", ' '},
        {"BOARDDELETEALL ", ' '},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        size_t n = strlen(fields[i].prefix);
        if (strncmp(line, fields[i].prefix, n)) {
            continue;
        }
        char *p = strchr(line + n, fields[i].separator);
        if (p) {
            upper_word(p + 1);
        }
        return;
    }
}

static char *last_argument(char *line) {
    char *space = strrchr(line, ' ');
    return space ? space + 1 : NULL;
}

static void normalize_mail(const ClassicInput *c, char *line) {
    if (!strncmp(line, "MAIL DRAFT ", 11) && strlen(line) >= 18 &&
        word_is(line + 11, 6, "DELETE")) {
        memcpy(line + 11, "DELETE", 6);
    }
    if (strncmp(line, "MAIL NOTIFY ", 12) && strncmp(line, "MAIL DROP ", 10) &&
        !(c->mail_mode && !strncmp(line, "DROP ", 5))) {
        return;
    }
    char *last = last_argument(line);
    if (!last) {
        return;
    }
    size_t n = strlen(last);
    if (word_is(last, n, "ON") || word_is(last, n, "OFF") || word_is(last, n, "CONFIRM")) {
        upper_word(last);
    }
}

static void normalize_arguments(const ClassicInput *c, char *line) {
    if (!strncmp(line, "MAIL SCAN ", 10)) {
        upper_word(line + 10);
    }
    if (!strncmp(line, "LINECONF ", 9)) {
        char *verb = line + 9;
        while (*verb == ' ') {
            verb++;
        }
        upper_word(verb);
    }
    if (!strncmp(line, "FIND ", 5) || !strncmp(line, "SCAN ", 5)) {
        char *scope = upper_word(line + 5);
        if (!strncmp(line + 5, "ASC ", 4) || !strncmp(line + 5, "DESC ", 5)) {
            upper_word(scope);
        }
    }
    normalize_field(line);
    normalize_mail(c, line);
    if (!strncmp(line, "BOARDPASS ", 10)) {
        char *p = strchr(line + 10, ' ');
        if (p && strlen(p) >= 5 && word_is(p + 1, 4, "NONE")) {
            memcpy(p + 1, "NONE", 4);
        }
    }
    if (!strncmp(line, "PROFILEVIS ", 11)) {
        char *last = last_argument(line);
        if (last) {
            upper_word(last);
        }
    }
}

/* Confirmation tokens are syntax only on operations that accept them. */
static void normalize_confirmation(char *line) {
    static const char *const confirm[] = {
        "AUTHOR ",      "MOVEBRANCH ", "BOARDDELETEALL ", "FILEDELETE ",   "FILEHIDE ",
        "FILERESTORE ", "WITHDRAW ",   "DISCONNECT ",     "BOARDDELETE ",  "MOVE ",
        "BOARDPASS ",   "GROUPMOVE ",  "BOARDGROUP ",     "FILEBOARDPASS "};
    char *last = last_argument(line);
    if (!last || !word_is(last, strlen(last), "CONFIRM")) {
        return;
    }
    for (size_t i = 0; i < sizeof(confirm) / sizeof(confirm[0]); i++) {
        if (!strncmp(line, confirm[i], strlen(confirm[i]))) {
            memcpy(last, "CONFIRM", 7);
            return;
        }
    }
}

void classic_input_normalize(const ClassicInput *c, char *line, size_t n) {
    /* Hidden input remains case-sensitive; only the exact cancellation token folds. */
    if (word_is(line, n, "/CANCEL")) {
        memcpy(line, "/CANCEL", 7);
        return;
    }
    if (c->memo) {
        return;
    }
    if (c->selection) {
        command_upper_bytes(line, line, n);
        return;
    }
    if (c->application || c->classic) {
        return;
    }
    if (c->secret) {
        return;
    }
    if (!strncmp(line, "//", 2)) {
        return;
    }
    normalize_words(c, line, n);
    if (text_entry(c) || c->input || c->mail_input) {
        return;
    }
    normalize_arguments(c, line);
    normalize_confirmation(line);
}
