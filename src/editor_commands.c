#include "editor_commands.h"
#include "command_word.h"
#include "decimal_input.h"
#include <string.h>

int editor_command_word(const char *line, const char *word) {
    return command_exact_argument(line, word, NULL);
}

/* Do not skip extra spaces. After the number only INSERT and REPLACE
 * accept a separator, and all following bytes belong to the new line. */
static DraftCommand draft_line_edit(EditorOperation operation, const char *args) {
    uint32_t number;
    const char *tail;
    if (!args || !decimal_content_prefix(args, &number, &tail) ||
        (*tail && (operation == EDITOR_DELETE || *tail != ' '))) {
        return (DraftCommand){.kind = DRAFT_INVALID};
    }
    return (DraftCommand){.kind = DRAFT_MUTATION,
                          .operation = operation,
                          .line = number,
                          .text = *tail ? tail + 1 : ""};
}

DraftCommand editor_draft_command(const char *line) {
    if (!strcmp(line, "/UNDO")) {
        return (DraftCommand){.kind = DRAFT_MUTATION, .operation = EDITOR_UNDO};
    }
    if (!strcmp(line, "/LINES")) {
        return (DraftCommand){.kind = DRAFT_LINES};
    }
    const char *args;
    if (command_exact_argument(line, "/TITLE", &args)) {
        return (DraftCommand){.kind = DRAFT_MUTATION,
                              .operation = EDITOR_SET_TITLE,
                              .text = args ? args : ""};
    }
    if (command_exact_argument(line, "/REPLACE", &args)) {
        return draft_line_edit(EDITOR_REPLACE, args);
    }
    if (command_exact_argument(line, "/DELETE", &args)) {
        return draft_line_edit(EDITOR_DELETE, args);
    }
    if (command_exact_argument(line, "/INSERT", &args)) {
        return draft_line_edit(EDITOR_INSERT, args);
    }
    return (DraftCommand){.kind = DRAFT_UNHANDLED};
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
        if (!decimal_content_prefix(p, &q->first, &p)) {
            return NULL;
        }
        q->last = q->first;
    }
    if (*p == '-') {
        p++;
        q->last = count;
        if (*p && !(search && *p == ' ') && !decimal_content_prefix(p, &q->last, &p)) {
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
        if (decimal_content_prefix(line, &q.first, &tail) && !*tail && q.first <= count) {
            q.kind = LINE_SELECT;
        }
        return q;
    }
    unsigned char key = command_ascii_upper((unsigned char)*line);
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
