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
        return (DraftCommand){
            .kind = DRAFT_MUTATION, .operation = EDITOR_SET_TITLE, .text = args ? args : ""};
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

static int range_ended(char ch, int search) {
    return !ch || (search && ch == ' ');
}

/* Search may omit the whole range, but not just the first number. */
static const char *line_range(LineCommand *q, const char *p, uint32_t count, int search) {
    if (range_ended(*p, search)) {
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
        if (!range_ended(*p, search) && !decimal_content_prefix(p, &q->last, &p)) {
            return NULL;
        }
    }
    return range_ended(*p, search) ? p : NULL;
}

static LineCommand range_command(LineCommandKind kind, const char *range, uint32_t count,
                                 uint32_t current) {
    if (!current || current > count + 1) {
        current = 1;
    }
    int whole = kind == LINE_LIST || kind == LINE_SEARCH;
    LineCommand q = {.first = whole ? 1 : current, .last = whole ? count : current};
    const char *tail = line_range(&q, range, count, kind == LINE_SEARCH);
    if (!tail) {
        return q;
    }
    if (kind == LINE_SEARCH) {
        return editor_search_command(count, q.first, q.last, tail);
    }
    /* An empty document still supports L. Only I accepts the position after the last line. */
    uint32_t limit = count + (kind == LINE_INSERT ? 1u : 0u);
    if ((kind == LINE_LIST && !count) || (q.first && q.first <= q.last && q.last <= limit)) {
        q.kind = kind;
    }
    return q;
}

LineCommand editor_line_command(const char *line, uint32_t count, uint32_t current) {
    if (*line >= '0' && *line <= '9') {
        LineCommand q = {0};
        const char *tail;
        if (decimal_content_prefix(line, &q.first, &tail) && !*tail && q.first <= count) {
            q.kind = LINE_SELECT;
        }
        return q;
    }
    switch (command_ascii_upper((unsigned char)*line)) {
    case 'N':
        return (LineCommand){.kind = line[1] ? LINE_HELP : LINE_NEW};
    case 'U':
        return (LineCommand){.kind = line[1] ? LINE_HELP : LINE_UPLOAD};
    case 'A':
        return (LineCommand){.kind = line[1] ? LINE_HELP : LINE_APPEND};
    case 'S':
        return range_command(LINE_SEARCH, line + 1, count, current);
    case 'L':
        return range_command(LINE_LIST, line + 1, count, current);
    case 'E':
        return range_command(LINE_EDIT, line + 1, count, current);
    case 'I':
        return range_command(LINE_INSERT, line + 1, count, current);
    case 'D':
        return range_command(LINE_DELETE, line + 1, count, current);
    case 'Q':
        return range_command(LINE_QUOTE, line + 1, count, current);
    default:
        return (LineCommand){.kind = LINE_HELP};
    }
}
