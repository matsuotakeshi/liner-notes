#include "editor_commands.h"
#include "store_limits.h"
#include <string.h>
static int editor_number(const char *p, uint32_t *number, const char **rest) {
    if (*p < '0' || *p > '9')
        return 0;
    uint32_t n = 0;
    while (*p >= '0' && *p <= '9') {
        unsigned digit = (unsigned)(*p++ - '0');
        if (n > (CONTENT_ID_MAX + 1 - digit) / 10)
            return 0;
        n = n * 10 + digit;
    }
    if (!n)
        return 0;
    *number = n;
    *rest = p;
    return 1;
}

int editor_command_word(const char *line, const char *word) {
    size_t n = strlen(word);
    return !strncmp(line, word, n) && (!line[n] || line[n] == ' ');
}
DraftCommand editor_draft_command(const char *line) {
    DraftCommand q = {0};
    if (!strcmp(line, "/UNDO")) {
        q.kind = DRAFT_MUTATION;
        q.operation = EDITOR_UNDO;
        return q;
    }
    if (!strcmp(line, "/LINES")) {
        q.kind = DRAFT_LINES;
        return q;
    }
    if (editor_command_word(line, "/TITLE")) {
        q.kind = DRAFT_MUTATION;
        q.operation = EDITOR_SET_TITLE;
        q.text = line[6] ? line + 7 : "";
        return q;
    }
    int replace = editor_command_word(line, "/REPLACE"),
        remove = editor_command_word(line, "/DELETE"),
        insert = editor_command_word(line, "/INSERT");
    if (!replace && !remove && !insert)
        return q;
    size_t prefix = replace ? 8 : 7;
    uint32_t number;
    const char *tail;
    q.kind = DRAFT_INVALID;
    if (!line[prefix] || !editor_number(line + prefix + 1, &number, &tail) || (remove && *tail) ||
        (!remove && *tail && *tail != ' '))
        return q;
    q.kind = DRAFT_MUTATION;
    q.operation = insert ? EDITOR_INSERT : replace ? EDITOR_REPLACE : EDITOR_DELETE;
    q.line = number;
    q.text = !remove && *tail ? tail + 1 : "";
    return q;
}

LineCommand editor_search_command(uint32_t count, uint32_t first, uint32_t last,
                                  const char *query) {
    LineCommand command = {.first = first, .last = last};
    if (!query || !first || first > last || last > count) {
        return command;
    }
    command.kind = LINE_SEARCH;
    command.query = query + strspn(query, " ");
    return command;
}

/* Search may omit the whole range, but not just the first number.
 * Only search accepts a space followed by query text after a range. */
static const char *line_range(LineCommand *q, const char *p, uint32_t count, int search) {
    if (!*p || (search && *p == ' ')) {
        return p;
    }
    if (*p != '-' || search) {
        if (!editor_number(p, &q->first, &p)) {
            return NULL;
        }
        q->last = q->first;
    }
    if (*p == '-') {
        p++;
        q->last = count;
        if (*p && !(search && *p == ' ') && !editor_number(p, &q->last, &p)) {
            return NULL;
        }
    }
    if (*p && !(search && *p == ' ')) {
        return NULL;
    }
    return p;
}

LineCommand editor_line_command(const char *line, uint32_t count, uint32_t current) {
    LineCommand q = {0};
    const char *tail;
    if (!current || current > count + 1) {
        current = 1;
    }
    if (*line >= '0' && *line <= '9') {
        if (editor_number(line, &q.first, &tail) && !*tail && q.first <= count) {
            q.kind = LINE_SELECT;
        }
        return q;
    }
    char key = *line;
    if (key >= 'a' && key <= 'z') {
        key -= 32;
    }
    if (key == 'N' && !line[1]) {
        q.kind = LINE_NEW;
        return q;
    }
    if (key == 'U' && !line[1]) {
        q.kind = LINE_UPLOAD;
        return q;
    }
    if (key == 'A' && !line[1]) {
        q.kind = LINE_APPEND;
        return q;
    }
    if (!key || !strchr("SLEIDQ", key)) {
        q.kind = LINE_HELP;
        return q;
    }
    int whole = key == 'L' || key == 'S';
    q.first = whole ? 1 : current;
    q.last = whole ? count : q.first;
    tail = line_range(&q, line + 1, count, key == 'S');
    if (!tail) {
        return q;
    }
    if (key == 'S') {
        return editor_search_command(count, q.first, q.last, tail);
    }
    if (!(key == 'L' && !count) &&
        (!q.first || q.first > q.last || q.last > count + (key == 'I' ? 1u : 0u))) {
        return q;
    }
    q.kind = key == 'L'   ? LINE_LIST
             : key == 'E' ? LINE_EDIT
             : key == 'I' ? LINE_INSERT
             : key == 'D' ? LINE_DELETE
                          : LINE_QUOTE;
    return q;
}
