#include "terminal_pager.h"
#include "utf8_scalar.h"
#include "terminal_cells.h"
#include "terminal_limits.h"
#include <string.h>
TerminalDimensions terminal_dimensions(unsigned columns, unsigned rows) {
    return (TerminalDimensions){terminal_columns_valid(columns) ? columns : 80,
                                terminal_rows_valid(rows) ? rows : 24};
}
/* Count common UTF-8 terminal cells without relying on the process locale. */
unsigned terminal_cell_width(const unsigned char *p, size_t available, size_t *bytes) {
    /* Layout measures a structurally complete sequence. Input validation
     * happens separately and a broken sequence advances by just one byte. */
    Utf8Sequence sequence = utf8_read_sequence(p, available);
    if (!sequence.length) {
        *bytes = 1;
        return 1;
    }
    *bytes = sequence.length;
    return terminal_layout_width(sequence.value);
}
unsigned terminal_text_width(const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    unsigned width = 0;
    while (*p) {
        /* Layout strings may include SGR (e.g. bold or reset). */
        if (p[0] == 27 && p[1] == '[') {
            const unsigned char *end = p + 2;
            while ((*end >= '0' && *end <= '9') || *end == ';' || *end == ':') {
                end++;
            }
            if (*end == 'm') {
                p = end + 1;
                continue;
            }
        }
        size_t bytes;
        width += terminal_cell_width(p, 4, &bytes);
        p += bytes;
    }
    return width;
}
size_t terminal_cells_prefix(const char *text, size_t length, unsigned width) {
    size_t offset = 0;
    unsigned used = 0;
    while (offset < length) {
        size_t bytes;
        unsigned cells =
            terminal_cell_width((const unsigned char *)text + offset, length - offset, &bytes);
        if (cells > width - used) {
            break;
        }
        used += cells;
        offset += bytes;
    }
    return offset;
}

/* Rendered menu templates may contain complete SGR and screen-control sequences. */
static size_t menu_control_bytes(const char *p, size_t length) {
    if (length < 3 || p[0] != '\033' || p[1] != '[') {
        return 0;
    }
    size_t i = 2;
    while (i < length && ((p[i] >= '0' && p[i] <= '9') || p[i] == ';')) {
        i++;
    }
    return i < length && (p[i] == 'm' || p[i] == 'J' || p[i] == 'H' || p[i] == 'K') ? i + 1 : 0;
}

size_t terminal_wrap_prefix(const char *text, size_t length, unsigned width) {
    size_t offset = 0, word_end = 0;
    unsigned used = 0;
    while (offset < length) {
        if (text[offset] == '\033') {
            size_t control = menu_control_bytes(text + offset, length - offset);
            if (control) {
                offset += control;
                continue;
            }
        }
        if (text[offset] == ' ' && offset && text[offset - 1] != ' ') {
            word_end = offset;
        }
        size_t bytes;
        unsigned cells =
            terminal_cell_width((const unsigned char *)text + offset, length - offset, &bytes);
        if (used + cells > width) {
            break;
        }
        used += cells;
        offset += bytes;
    }
    return offset == length || !word_end ? offset : word_end;
}
int terminal_pager_render(const char *text, size_t *offset, unsigned columns, unsigned rows,
                          char *out, size_t capacity) {
    if (capacity < 5) {
        if (capacity) {
            *out = 0;
        }
        return -1;
    }
    TerminalDimensions size = terminal_dimensions(columns, rows);
    size_t used = 0;
    unsigned lines = 0, col = 0, limit = size.rows - 3, width = size.columns - 1;
    while (text[*offset] && lines < limit) {
        const unsigned char *p = (const unsigned char *)text + *offset;
        size_t line_break = 0;
        if (*p == '\r' || *p == '\n') {
            line_break = (*p == '\r' && p[1] == '\n') ? 2 : 1;
        }
        size_t bytes = 0;
        unsigned cells = line_break ? 0 : terminal_cell_width(p, 4, &bytes);
        if (line_break || col + cells > width) {
            if (capacity - used <= 2) {
                break;
            }
            out[used++] = '\r';
            out[used++] = '\n';
            /* A soft wrap leaves the entire character for the next line or page. */
            *offset += line_break;
            lines++;
            col = 0;
            continue;
        }
        if (capacity - used <= bytes) {
            break;
        }
        memcpy(out + used, p, bytes);
        used += bytes;
        *offset += bytes;
        col += cells;
    }
    out[used] = 0;
    return text[*offset] != 0;
}
int terminal_pager_response(const char *text) {
    static const char *prefixes[] = {
        "ARTICLE ",   "PREVIEW ",    "DRAFT LINES ", "NOTES ",     "TREE ",     "UNREAD ",
        "LIST ",      "SEARCH ",     "AUDIT ",       "FIND ",      "NEWS ",     "INFO ",
        "PROFILE ",   "PROFILES ",   "FILES",        "FILE ",      "FILEAUDIT", "FILECATEGORIES",
        "FILEBOARDS", "FILENEWS",    "FILEHISTORY",  "FILETEXT",   "USERTABLE", "USERLOG",
        "BOARDLOG",   "BOARDACCESS", "BOARDS\r\n",   "MEMBERS\r\n"};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        if (!strncmp(text, prefixes[i], strlen(prefixes[i]))) {
            return 1;
        }
    }
    return 0;
}
