/** @file
 * @brief Terminal menu layout shared by the interactive adapters.
 * Only render the caller's labels. Command dispatch and adapter changes stay with the session.
 */
#include "session_io.h"
#include "display_line.h"
#include "terminal_pager.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static TerminalDimensions menu_dimensions(const Session *s) {
    TerminalDimensions size = terminal_dimensions(s->connection.columns, s->connection.rows);
    if (size.columns > 100) {
        size.columns = 100;
    }
    return size;
}

static void menu_line(Session *s, const char *line, TerminalDimensions size) {
    char page[1024];
    size_t offset = 0;
    while (terminal_pager_render(line, &offset, size.columns, size.rows, page, sizeof(page)) > 0) {
        session_impl_queue_text(s, page);
    }
    session_impl_queue_text(s, page);
}

void session_menu_wrap(Session *s, const char *text) {
    TerminalDimensions size = menu_dimensions(s);
    char *row = malloc(strlen(text) + 3);
    if (!row) {
        menu_line(s, text, size);
        return;
    }
    while (*text) {
        DisplayLine line = display_line_span(text);
        size_t remaining = line.length;
        if (!remaining) {
            session_impl_queue_text(s, "\r\n");
        }
        while (remaining) {
            size_t count = terminal_wrap_prefix(text, remaining, size.columns - 1);
            memcpy(row, text, count);
            memcpy(row + count, "\r\n", 3);
            session_impl_queue_text(s, row);
            text += count;
            remaining -= count;
            while (remaining && *text == ' ') {
                text++;
                remaining--;
            }
        }
        text += line.ending;
    }
    free(row);
}

void session_menu_heading(Session *s, const char *en, const char *ja) {
    TerminalDimensions size = menu_dimensions(s);
    char separator[103];
    unsigned length = size.columns - 1;
    memset(separator, '-', length);
    memcpy(separator + length, "\r\n", 3);
    menu_line(s, session_ui_snapshot(s).language == LANGUAGE_JA ? ja : en, size);
    session_impl_queue_text(s, "\r\n");
    session_impl_queue_text(s, separator);
}

void session_menu_items(Session *s, unsigned max_columns, const SessionMenuItem *items,
                        size_t count) {
    if (!max_columns || !count) {
        return;
    }
    TerminalDimensions size = menu_dimensions(s);
    const int japanese = session_ui_snapshot(s).language == LANGUAGE_JA;
    unsigned key_width = 0, label_width = 0;
    for (size_t i = 0; i < count; i++) {
        unsigned key = terminal_text_width(items[i].key);
        unsigned label = terminal_text_width(japanese ? items[i].ja : items[i].en);
        if (key > key_width) {
            key_width = key;
        }
        if (label > label_width) {
            label_width = label;
        }
    }
    const unsigned stride = key_width + 2 + label_width + 3;
    unsigned columns = (size.columns - 1 + 3) / stride;
    if (!columns) {
        columns = 1;
    }
    if (columns > max_columns) {
        columns = max_columns;
    }
    for (size_t i = 0; i < count; i++) {
        const char *label = japanese ? items[i].ja : items[i].en;
        const unsigned width = terminal_text_width(items[i].key);
        char entry[512];
        snprintf(entry, sizeof(entry), "%s%*s%s", items[i].key, (int)(key_width - width + 2), "",
                 label);
        menu_line(s, entry, size);
        if ((i + 1) % columns == 0 || i + 1 == count) {
            session_impl_queue_text(s, "\r\n");
        } else {
            char gap[103];
            unsigned fill = label_width - terminal_text_width(label);
            memset(gap, ' ', fill);
            memcpy(gap + fill, " | ", 4);
            session_impl_queue_text(s, gap);
        }
    }
}

static void menu_repeat(Session *s, char ch, unsigned count) {
    char fill[103];
    memset(fill, ch, count);
    fill[count] = 0;
    session_impl_queue_text(s, fill);
}

static unsigned group_width(const SessionMenuGroup *group, int japanese, unsigned *key) {
    unsigned label = 0;
    *key = 0;
    for (size_t i = 0; i < group->count; i++) {
        const SessionMenuItem *item = &group->items[i];
        unsigned k = terminal_text_width(item->key),
                 l = terminal_text_width(japanese ? item->ja : item->en);
        if (k > *key) {
            *key = k;
        }
        if (l > label) {
            label = l;
        }
    }
    unsigned heading = terminal_text_width(japanese ? group->ja : group->en) + 2;
    unsigned entry = *key + 2 + label;
    return entry > heading ? entry : heading;
}

/* Render a validated static panel definition using the common catalog and
 * macro engine. Keys and labels are presentation only; command handling
 * never reads this table. The borrowed pointers expire after the draw. */
static char *take_column(char **fields) {
    char *value = *fields;
    if (value) {
        char *next = strchr(value, '~');
        if (next) {
            *next++ = 0;
        }
        *fields = next;
    }
    return value;
}

static int parse_panel_row(char *line, SessionPanelRow *row) {
    if (!strcmp(line, "-")) {
        return 1;
    }
    for (size_t col = 0; col < 2 && line; col++) {
        char *key = take_column(&line);
        char *label = take_column(&line);
        if (!label || strlen(key) > 48 || strlen(label) > 144 || (!*key != !*label)) {
            return 0;
        }
        if (*key) {
            row->items[col] = (SessionMenuItem){key, label, label};
        }
    }
    return line == NULL;
}

int session_menu_panel_rows(char *text, SessionPanelRow *rows, size_t *count, size_t limit,
                            char **title) {
    char *line = text;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) {
            *next++ = 0;
        }
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r') {
            line[--n] = 0;
        }
        if (!*title) {
            if (!n || n > 160) {
                return 0;
            }
            *title = line;
        } else if (n) {
            if (*count == limit) {
                return 0;
            }
            SessionPanelRow *row = &rows[(*count)++];
            if (!parse_panel_row(line, row)) {
                return 0;
            }
        }
        line = next;
    }
    return *title != NULL;
}

typedef struct {
    size_t columns;
    unsigned width, keys[3];
} GroupLayout;

/* Keep the widest layout that fits. A single column may still need wrapping. */
static GroupLayout group_layout(const SessionMenuGroup *groups, size_t remaining, unsigned usable,
                                int japanese) {
    GroupLayout layout = {.columns = remaining < 3 ? remaining : 3};
    for (;;) {
        layout.width = (usable - 3 * (layout.columns - 1)) / layout.columns;
        size_t i = 0;
        while (i < layout.columns &&
               group_width(&groups[i], japanese, &layout.keys[i]) <= layout.width) {
            i++;
        }
        if (i == layout.columns || layout.columns == 1) {
            return layout;
        }
        layout.columns--;
    }
}

static void group_heading(Session *s, const char *heading, unsigned width, int last) {
    unsigned cells = terminal_text_width(heading);
    if (cells >= width) {
        session_menu_wrap(s, heading);
        return;
    }
    session_impl_queue_text(s, heading);
    menu_repeat(s, ' ', 1);
    menu_repeat(s, '-', width - cells - 1);
    session_impl_queue_text(s, last ? "\r\n" : "   ");
}

static void group_row(Session *s, const SessionMenuGroup *groups, const GroupLayout *layout,
                      size_t row, int japanese) {
    for (size_t i = 0; i < layout->columns; i++) {
        unsigned cells = 0;
        if (row < groups[i].count) {
            const SessionMenuItem *item = &groups[i].items[row];
            const char *label = japanese ? item->ja : item->en;
            char entry[256];
            int gap = (int)(layout->keys[i] + 2 - terminal_text_width(item->key));
            snprintf(entry, sizeof(entry), "%s%*s%s", item->key, gap, "", label);
            cells = terminal_text_width(entry);
            if (cells > layout->width) {
                session_menu_wrap(s, entry);
                continue;
            }
            session_impl_queue_text(s, entry);
        }
        if (i + 1 < layout->columns) {
            menu_repeat(s, ' ', layout->width - cells);
            session_impl_queue_text(s, " | ");
        } else {
            session_impl_queue_text(s, "\r\n");
        }
    }
}

void session_menu_groups(Session *s, const char *en, const char *ja, const SessionMenuGroup *groups,
                         size_t count) {
    const int japanese = session_ui_snapshot(s).language == LANGUAGE_JA;
    TerminalDimensions size = menu_dimensions(s);
    const unsigned usable = size.columns > 79 ? 78 : size.columns - 1;
    const char *title = japanese ? ja : en;
    unsigned title_width = terminal_text_width(title);
    if (title_width < usable) {
        menu_repeat(s, ' ', usable - title_width);
    }
    session_menu_wrap(s, title);

    for (size_t first = 0; first < count;) {
        const SessionMenuGroup *block = &groups[first];
        GroupLayout layout = group_layout(block, count - first, usable, japanese);
        size_t rows = 0;
        for (size_t i = 0; i < layout.columns; i++) {
            const char *heading = japanese ? block[i].ja : block[i].en;
            group_heading(s, heading, layout.width, i + 1 == layout.columns);
            if (block[i].count > rows) {
                rows = block[i].count;
            }
        }
        for (size_t row = 0; row < rows; row++) {
            group_row(s, block, &layout, row, japanese);
        }
        first += layout.columns;
        if (first < count) {
            session_impl_queue_text(s, "\r\n");
        }
    }
}
