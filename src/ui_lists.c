#include "ui_format_internal.h"
#include "display_line.h"
#include <stdio.h>
#include <string.h>

static void query_heading(UiOutput *t, const Ui *ui, MessageId message, const char *query) {
    const char *stock = ui_text(ui, message);
    if (t->render && stock[0] == '\r') {
        ui_append(t, "\r\n");
    }
    if (!ui_render_reply(t, message, &(UiReplyData){.query = query})) {
        ui_append(t, stock, query);
    }
}

/* These vault lists have their own navigation hints. Pagination is a
 * separate line, unlike the action prompt used for an ordinary file list. */
static const struct {
    const char *heading;
    int view;
    MessageId title;
    MessageId hint;
} vault_lists[] = {
    {"FILEAUDIT", UI_FILEAUDIT, MSG_VAUDIT, MSG_VAUDIT_HINT},
    {"FILEBOARDS", UI_FILEBOARDS, MSG_VBOARDS, MSG_VBOARDS_HINT},
    {"FILECATEGORIES", UI_FILECATEGORIES, MSG_VCATEGORIES, MSG_VCATEGORIES_HINT},
};

static int file_heading(Ui *u, const char *first, UiOutput *t) {
    if (!strcmp(first, "FILES")) {
        u->view = UI_FILES;
        u->file_mode = 0;
        ui_reply(t, u, MSG_FILES, 0, 0);
        return 1;
    }
    for (size_t i = 0; i < sizeof(vault_lists) / sizeof(*vault_lists); i++) {
        if (!strcmp(first, vault_lists[i].heading)) {
            u->view = vault_lists[i].view;
            ui_reply(t, u, vault_lists[i].title, 0, 0);
            return 1;
        }
    }
    return 0;
}

/* Keep the displayed query and the query retained for paging identical. */
static int search_heading(Ui *u, const char *first, UiOutput *t) {
    const struct {
        const char *prefix;
        int view;
        MessageId message;
        char *query;
        size_t capacity;
        int file_mode;
    } searches[] = {
        {"FILESEARCH ", UI_FILES, MSG_FILE_SEARCH, u->file_query, sizeof(u->file_query), 1},
        {"FILESIN ", UI_FILES, MSG_FILE_IN, u->file_query, sizeof(u->file_query), 2},
        {"FILENEWS ", UI_FILES, MSG_FILE_NEWS, u->file_query, sizeof(u->file_query), 3},
        {"NEWS ", UI_NEWS, MSG_NEWS, u->find_query, sizeof(u->find_query), 0},
        {"FIND ", UI_FIND, MSG_FIND, u->find_query, sizeof(u->find_query), 0},
        {"PROFILES ", UI_PROFILES, MSG_PROFILES, u->profile_query, sizeof(u->profile_query), 0},
        {"SEARCH ", UI_SEARCH, MSG_SEARCH, u->search, sizeof(u->search), 0},
    };
    for (size_t i = 0; i < sizeof(searches) / sizeof(*searches); i++) {
        size_t length = strlen(searches[i].prefix);
        if (strncmp(first, searches[i].prefix, length)) {
            continue;
        }
        u->view = searches[i].view;
        if (u->view == UI_FILES) {
            u->file_mode = searches[i].file_mode;
        }
        snprintf(searches[i].query, searches[i].capacity, "%.*s", (int)searches[i].capacity - 1,
                 first + length);
        query_heading(t, u, searches[i].message, searches[i].query);
        return 1;
    }
    return 0;
}

static int board_heading(Ui *u, const char *first, UiOutput *t) {
    unsigned id;
    if (sscanf(first, "AUDIT %u", &id) == 1) {
        u->view = UI_AUDIT;
        u->audit_article = 0;
        u->audit_actor = 0;
        sscanf(first, "AUDIT %u ARTICLE %u ACTORID %u", &id, &u->audit_article, &u->audit_actor);
        ui_reply(t, u, MSG_AUDIT, 0, 0);
        if (u->audit_article) {
            ui_reply(t, u, MSG_AUDIT_FILTER_ARTICLE, u->audit_article, 0);
        }
        if (u->audit_actor) {
            ui_reply(t, u, MSG_AUDIT_FILTER_ACTOR, u->audit_actor, 0);
        }
        return 1;
    }
    if (!strcmp(first, "MEMBERS")) {
        u->view = UI_MEMBERS;
        ui_reply(t, u, MSG_MEMBERS, 0, 0);
        return 1;
    }
    if (!strcmp(first, "BOARDS")) {
        u->view = UI_BOARDS;
        ui_reply(t, u, MSG_BOARDS, 0, 0);
        return 1;
    }
    if (!strncmp(first, "NOTES UNREAD ", 13)) {
        u->view = UI_NOTES;
        u->notes_unread = 1;
        query_heading(t, u, MSG_NOTES_UNREAD, first + 13);
        return 1;
    }
    if (!strncmp(first, "NOTES ", 6)) {
        u->view = UI_NOTES;
        u->notes_unread = 0;
        query_heading(t, u, MSG_NOTES, first + 6);
        return 1;
    }
    if (sscanf(first, "TREE %u", &id) == 1) {
        u->view = UI_TREE;
        u->tree = id;
        ui_reply(t, u, MSG_TREE, id, 0);
        return 1;
    }
    if (!strncmp(first, "UNREAD ", 7)) {
        u->view = UI_UNREAD;
        query_heading(t, u, MSG_UNREAD, first + 7);
        return 1;
    }
    if (!strncmp(first, "LIST ", 5)) {
        u->view = UI_LIST;
        query_heading(t, u, MSG_LIST, first + 5);
        return 1;
    }
    return 0;
}

/* An unrecognized ordinary row is shown verbatim. A malformed vault
 * audit row instead aborts the response, without a raw fallback. */
typedef enum { ROW_UNKNOWN, ROW_SHOWN, ROW_INVALID } RowResult;

static RowResult vault_audit_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, target;
    char date[40];
    char actor_id[80], before[241], after[241], kind;
    if (sscanf(row, "VEVENT %u %u %39s %c\t%79[^\t]\t%240[^\t]\t%240[^\r\n]", &id, &target, date,
               &kind, actor_id, before, after) != 7) {
        return ROW_INVALID;
    }
    ui_append(t, ui_text(u, MSG_VAUDIT_ROW), id, target,
              !strcmp(date, "unknown") ? ui_text(u, MSG_UNKNOWN_DATE) : date,
              ui_vault_action_label(u, kind),
              !strcmp(actor_id, "unknown") ? ui_text(u, MSG_VUNKNOWN) : actor_id);
    if (kind == 'Q') {
        ui_append(t, "  Protocol: %s -> %s\r\n", before, after);
    }
    if (kind == 'C') {
        ui_append(t, ui_text(u, MSG_VCATEGORY_CHANGE), before, after);
    }
    return ROW_SHOWN;
}

static RowResult file_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, count;
    int used = 0;
    if (u->view == UI_FILES && sscanf(row, "FILEITEM %u %u %n", &id, &count, &used) == 2 && used) {
        if (!ui_render_reply(t, MSG_FILE_ROW,
                             &(UiReplyData){.item = id, .size = count, .title = row + used})) {
            ui_append(t, ui_text(u, MSG_FILE_ROW), id, count, row + used);
        }
        return ROW_SHOWN;
    }
    if (u->view == UI_FILES && !strncmp(row, "FILEDETAIL ", 11)) {
        ui_append(t, "  %s\r\n", row + 11);
        return ROW_SHOWN;
    }
    if (u->view == UI_FILEBOARDS && sscanf(row, "VBOARD %u %n", &count, &used) == 1 && used) {
        ui_append(t, ui_text(u, MSG_VBOARD_ROW), row + used,
                  ui_text(u, count ? MSG_WRITABLE : MSG_READ_ONLY));
        return ROW_SHOWN;
    }
    if (u->view == UI_FILECATEGORIES && sscanf(row, "VCATEGORY %u %n", &count, &used) == 1 &&
        used) {
        if (!ui_render_reply(t, MSG_VCATEGORY_ROW,
                             &(UiReplyData){.number = count, .title = row + used})) {
            ui_append(t, ui_text(u, MSG_VCATEGORY_ROW), count, row + used);
        }
        return ROW_SHOWN;
    }
    if (u->view == UI_FILEAUDIT) {
        return vault_audit_row(u, row, t);
    }
    return ROW_UNKNOWN;
}

static RowResult search_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, board, parent;
    int used = 0;
    if ((u->view == UI_FIND || u->view == UI_NEWS) &&
        sscanf(row, "%u %u %u %n", &id, &board, &parent, &used) == 3 && used) {
        if (!ui_render_reply(
                t, MSG_FIND_ROW,
                &(UiReplyData){
                    .item = id, .number = board, .related = parent, .title = row + used})) {
            ui_append(t, ui_text(u, MSG_FIND_ROW), id, board, parent, row + used);
        }
        return ROW_SHOWN;
    }
    return ROW_UNKNOWN;
}

static MessageId audit_action_message(const char *action) {
    static const struct {
        const char *name;
        MessageId message;
    } actions[] = {
        {"CHAT_KICK", MSG_AUDIT_CHAT_KICK}, {"WITHDRAW", MSG_AUDIT_WITHDRAW},
        {"RETITLE", MSG_AUDIT_RETITLE},     {"AUTHOR", MSG_AUDIT_AUTHOR},
        {"HIDE", MSG_AUDIT_HIDE},           {"RESTORE", MSG_AUDIT_RESTORE},
        {"SUSPEND", MSG_AUDIT_SUSPEND},
    };
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
        if (!strcmp(action, actions[i].name)) {
            return actions[i].message;
        }
    }
    return MSG_AUDIT_RESUME;
}

static RowResult member_or_audit_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, actor, target, board;
    int used = 0;
    char date[40], name[33], action[16];
    if (u->view == UI_PROFILES && sscanf(row, "%u %32s %n", &id, name, &used) == 2 && used) {
        if (!ui_render_reply(t, MSG_PROFILE_ROW,
                             &(UiReplyData){.item = id, .author = name, .title = row + used})) {
            ui_append(t, ui_text(u, MSG_PROFILE_ROW), id, name, row + used);
        }
        return ROW_SHOWN;
    }
    if (u->view == UI_AUDIT && sscanf(row, "EVENT %u %39s %u %32s %15s %u %u", &id, date, &actor,
                                      name, action, &target, &board) == 7) {
        MessageId label = audit_action_message(action);
        const char *stamp = !strcmp(date, "unknown") ? ui_text(u, MSG_UNKNOWN_DATE) : date;
        if (board) {
            ui_append(t, ui_text(u, MSG_AUDIT_ARTICLE_ROW), id, stamp, actor, name,
                      ui_text(u, label), target, board);
        } else {
            ui_append(t, ui_text(u, MSG_AUDIT_MEMBER_ROW), id, stamp, actor, name,
                      ui_text(u, label), target);
        }
        return ROW_SHOWN;
    }
    if (u->view == UI_MEMBERS && ui_format_member_row(u, row, t)) {
        return ROW_SHOWN;
    }
    return ROW_UNKNOWN;
}

enum { TREE_INDENT_LIMIT = 12 };

static int tree_indent(unsigned depth) {
    return (int)(depth > TREE_INDENT_LIMIT ? TREE_INDENT_LIMIT : depth) * 2;
}

static void append_article_link(const Ui *u, UiOutput *t, MessageId message, unsigned id,
                                unsigned related, const char *title) {
    if (!ui_render_reply(t, message,
                         &(UiReplyData){.item = id, .related = related, .title = title})) {
        ui_append(t, ui_text(u, message), id, title, related);
    }
}

static RowResult note_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, count, latest;
    char updated[40], unread[16];
    int used = 0;
    if (sscanf(row, "#%u replies=%u latest=%u updated=%39s unread=%15s %n", &id, &count, &latest,
               updated, unread, &used) != 5 ||
        !used) {
        return ROW_UNKNOWN;
    }
    const char *date = !strcmp(updated, "unknown") ? NULL : updated;
    if (!ui_render_reply(t, MSG_NOTE_ROW,
                         &(UiReplyData){.item = id,
                                        .number = latest,
                                        .replies = count,
                                        .title = row + used,
                                        .date = date,
                                        .unread = unread})) {
        ui_append(t, ui_text(u, MSG_NOTE_ROW), id, row + used, count, latest,
                  date ? date : ui_text(u, MSG_UNKNOWN_DATE), unread);
    }
    return ROW_SHOWN;
}

static RowResult board_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, parent, depth;
    int used = 0;
    char field[40], unread[16];
    if (sscanf(row, " #%u parent=%u depth=%u write=%39s unread=%15s %n", &id, &parent, &depth,
               field, unread, &used) == 5 &&
        used) {
        ui_append(t, ui_text(u, MSG_BOARD_UNREAD_ROW), tree_indent(depth), "", id, row + used,
                  !strcmp(field, "yes") ? ui_text(u, MSG_WRITABLE) : ui_text(u, MSG_READ_ONLY),
                  unread);
        return ROW_SHOWN;
    }
    return ROW_UNKNOWN;
}

static RowResult tree_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, parent, depth;
    int used = 0;
    if (sscanf(row, " #%u parent=%u depth=%u %n", &id, &parent, &depth, &used) == 3 && used) {
        ui_append(t, "%*s%u  %s%s", tree_indent(depth), "", id, row + used,
                  depth > TREE_INDENT_LIMIT ? "" : "\r\n");
        if (depth > TREE_INDENT_LIMIT) {
            ui_append(t, ui_text(u, MSG_DEPTH), depth);
        }
        return ROW_SHOWN;
    }
    return ROW_UNKNOWN;
}

static RowResult article_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id, parent, depth;
    int used = 0;
    if (sscanf(row, "WITHDRAWN %u PARENT %u DEPTH %u", &id, &parent, &depth) == 3) {
        ui_append(t, ui_text(u, MSG_WITHDRAWN), id, parent);
        return ROW_SHOWN;
    }
    if (sscanf(row, "HIDDEN %u PARENT %u DEPTH %u", &id, &parent, &depth) == 3) {
        ui_append(t, ui_text(u, MSG_HIDDEN_ROW), u->view == UI_TREE ? tree_indent(depth) : 0, "",
                  id, parent);
        return ROW_SHOWN;
    }
    if (u->view == UI_BOARDS) {
        return board_row(u, row, t);
    }
    if (u->view == UI_TREE) {
        return tree_row(u, row, t);
    }
    if (u->view == UI_NOTES) {
        return note_row(u, row, t);
    }
    if (u->view == UI_UNREAD && sscanf(row, "#%u root=%u %n", &id, &parent, &used) == 2 && used) {
        append_article_link(u, t, MSG_UNREAD_ROW, id, parent, row + used);
        return ROW_SHOWN;
    }
    if ((u->view == UI_LIST || u->view == UI_SEARCH) &&
        sscanf(row, "%u %u %n", &id, &parent, &used) == 2 && used) {
        append_article_link(u, t, MSG_LIST_ROW, id, parent, row + used);
        return ROW_SHOWN;
    }
    return ROW_UNKNOWN;
}

/* Vault audit must be checked before the generic withdrawn/hidden
 * markers. Unknown rows use their original spelling and a single CRLF. */
static int list_row(const Ui *u, const char *row, UiOutput *t) {
    RowResult result = file_row(u, row, t);
    if (result != ROW_UNKNOWN) {
        return result == ROW_SHOWN;
    }
    if (search_row(u, row, t) == ROW_SHOWN || member_or_audit_row(u, row, t) == ROW_SHOWN ||
        article_row(u, row, t) == ROW_SHOWN) {
        return 1;
    }
    ui_append(t, "%s\r\n", row);
    return 1;
}

static MessageId list_action(int view) {
    switch (view) {
    case UI_BOARDS:
        return MSG_SELECT_BOARD;
    case UI_MEMBERS:
    case UI_PROFILES:
        return MSG_MEMBER_SELECT;
    case UI_AUDIT:
        return MSG_AUDIT_SELECT;
    case UI_FILES:
        return MSG_FILE_SELECT;
    default:
        return MSG_READ_ARTICLE;
    }
}

static void list_footer(const Ui *u, UiOutput *t, int rows) {
    if (!rows) {
        MessageId empty = MSG_EMPTY;
        if (u->view == UI_AUDIT) {
            empty = MSG_AUDIT_EMPTY;
        } else if (u->view == UI_SEARCH) {
            empty = MSG_SEARCH_EMPTY;
        }
        ui_reply(t, u, empty, 0, 0);
    }
    for (size_t i = 0; i < sizeof(vault_lists) / sizeof(*vault_lists); i++) {
        if (u->view != vault_lists[i].view) {
            continue;
        }
        ui_reply(t, u, vault_lists[i].hint, 0, 0);
        if (u->next && !ui_render_reply(t, MSG_NEXT_PAGE, &(UiReplyData){.next = u->next})) {
            ui_append(t, "%s\r\n", ui_text(u, MSG_NEXT_PAGE));
        }
        return;
    }
    MessageId action = list_action(u->view);
    if (!ui_render_reply(t, action, &(UiReplyData){.next = u->next})) {
        ui_append(t, ui_text(u, MSG_LIST_HINT), ui_text(u, action),
                  u->next ? ui_text(u, MSG_NEXT_PAGE) : "");
    }
    if (u->view == UI_AUDIT) {
        ui_guide(t, u, MSG_AUDIT_NAV);
    }
}

static int list_body(Ui *u, const char *wire, UiOutput *t) {
    unsigned id;
    u->next = 0;
    int rows = 0;
    const char *p = strstr(wire, "\r\n");
    if (!p) {
        return 0;
    }
    p += 2;
    while (*p) {
        DisplayLine line = display_line_span(p);
        size_t len = line.length;
        char row[2048];
        if (len >= sizeof(row)) {
            return 0;
        }
        memcpy(row, p, len);
        row[len] = 0;
        if (sscanf(row, "END NEXT %u", &id) == 1) {
            u->next = id;
            break;
        }
        rows++;

        if (!list_row(u, row, t)) {
            return 0;
        }
        p += len + line.ending;
    }

    list_footer(u, t, rows);
    return 1;
}

/* Heading selection sets the view even when the body is malformed.
 * A failed renderer stops output but does not suppress cursor updates. */
int ui_format_list(Ui *u, const char *first, const char *wire, UiOutput *t) {
    if (!file_heading(u, first, t) && !search_heading(u, first, t) && !board_heading(u, first, t)) {
        return 0;
    }
    if (!list_body(u, wire, t)) {
        t->reply.failed = 1;
    }
    return 1;
}
