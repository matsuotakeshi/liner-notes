#include "classic_input.h"
#include <string.h>
static int word_is(const char *p, size_t n, const char *word) {
    if (strlen(word) != n) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned c = (unsigned char)p[i];
        if (c >= 'a' && c <= 'z') {
            c -= 32;
        }
        if (c != (unsigned char)word[i]) {
            return 0;
        }
    }
    return 1;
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
    if (c->editing || c->chatting || c->gather || c->talk) {
        if (!size || line[0] != '/') {
            return !c->chatting && c->editing && c->line_editor && !c->editor_input &&
                   !memchr(line, ' ', size);
        }
        if (size > 1 && line[1] == '/') {
            return 0;
        }
        const char *space = memchr(line, ' ', size);
        if (!space) {
            return 1;
        }
        size_t first = (size_t)(space - line);
        return (word_is(line, first, "/EDITOR") || word_is(line, first, "/LANG") ||
                word_is(line, first, "/NOTIFY")) &&
               !memchr(space + 1, ' ', size - first - 1);
    }
    const char *space = memchr(line, ' ', size);
    if (!space) {
        return 1;
    }
    size_t n = (size_t)(space - line), offset = n + 1;
    const char *words[] = {
        "MENUMODE",  "BOARDGUEST", "LANG",      "HELP",        "PAGER",    "PREFS", "PROTOCOL",
        "EDITOR",    "MAIL",       "BATCH",     "CHAT",        "TALK",     "NOTES", "USERLOG",
        "USERTABLE", "USERSTATS",  "FILESTATS", "FILEHISTORY", "SHUTDOWN", "AUDIT", "FIND",
        "SCAN",      "NEWS",       "NOTIFY",    "DRAFT",       "BUFFER",   "CHECK"};
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (word_is(line, n, words[i])) {
            return !memchr(line + offset, ' ', size - offset);
        }
    }
    return 0;
}
static char *upper_word(char *p) {
    for (; *p && *p != ' '; p++) {
        if (*p >= 'a' && *p <= 'z') {
            *p -= 32;
        }
    }
    return *p ? p + 1 : p;
}
static void upper_text(char *text) {
    for (; *text; text++) {
        if (*text >= 'a' && *text <= 'z') {
            *text -= 32;
        }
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
        upper_text(line);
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
    for (size_t i = 0; i < n; i++) {
        if (classic_input_uppercase(c, line, i) && line[i] >= 'a' && line[i] <= 'z') {
            line[i] = (char)(line[i] - 32);
        }
    }
    if (c->editing || c->chatting || c->gather || c->talk || c->input || c->mail_input) {
        return;
    }
    normalize_arguments(c, line);
    normalize_confirmation(line);
}
