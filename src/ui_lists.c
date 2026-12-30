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

static int file_heading(Ui *u, const char *first, UiOutput *t) {
    if (!strcmp(first, "FILES")) {
        u->view = UI_FILES;
        u->file_mode = 0;
        ui_reply(t, u, MSG_FILES, 0, 0);
        return 1;
    }
    static const struct {
        const char *prefix;
        int mode;
        MessageId message;
    } queries[] = {{"FILESEARCH ", 1, MSG_FILE_SEARCH},
                   {"FILESIN ", 2, MSG_FILE_IN},
                   {"FILENEWS ", 3, MSG_FILE_NEWS}};
    for (size_t i = 0; i < sizeof(queries) / sizeof(*queries); i++) {
        size_t length = strlen(queries[i].prefix);
        if (strncmp(first, queries[i].prefix, length)) {
            continue;
        }
        u->view = UI_FILES;
        u->file_mode = queries[i].mode;
        snprintf(u->file_query, sizeof(u->file_query), "%.129s", first + length);
        query_heading(t, u, queries[i].message, u->file_query);
        return 1;
    }
    if (!strcmp(first, "FILEAUDIT")) {
        u->view = UI_FILEAUDIT;
        ui_reply(t, u, MSG_VAUDIT, 0, 0);
        return 1;
    }
    if (!strcmp(first, "FILEBOARDS")) {
        u->view = UI_FILEBOARDS;
        ui_reply(t, u, MSG_VBOARDS, 0, 0);
        return 1;
    }
    if (!strcmp(first, "FILECATEGORIES")) {
        u->view = UI_FILECATEGORIES;
        ui_reply(t, u, MSG_VCATEGORIES, 0, 0);
        return 1;
    }
    return 0;
}

static int search_heading(Ui *u, const char *first, UiOutput *t) {
    if (!strncmp(first, "NEWS ", 5)) {
        u->view = UI_NEWS;
        snprintf(u->find_query, sizeof(u->find_query), "%.159s", first + 5);
        query_heading(t, u, MSG_NEWS, u->find_query);
        return 1;
    }
    if (!strncmp(first, "FIND ", 5)) {
        u->view = UI_FIND;
        snprintf(u->find_query, sizeof(u->find_query), "%.159s", first + 5);
        query_heading(t, u, MSG_FIND, u->find_query);
        return 1;
    }
    if (!strncmp(first, "PROFILES ", 9)) {
        u->view = UI_PROFILES;
        snprintf(u->profile_query, sizeof(u->profile_query), "%.80s", first + 9);
        query_heading(t, u, MSG_PROFILES, u->profile_query);
        return 1;
    }
    if (!strncmp(first, "SEARCH ", 7)) {
        u->view = UI_SEARCH;
        snprintf(u->search, sizeof(u->search), "%.80s", first + 7);
        query_heading(t, u, MSG_SEARCH, u->search);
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

static void list_footer(const Ui *u, UiOutput *t, int rows) {
    if (!rows) {
        ui_reply(t, u,
                 u->view == UI_AUDIT    ? MSG_AUDIT_EMPTY
                 : u->view == UI_SEARCH ? MSG_SEARCH_EMPTY
                                        : MSG_EMPTY,
                 0, 0);
    }
    if (u->view == UI_FILEAUDIT || u->view == UI_FILEBOARDS || u->view == UI_FILECATEGORIES) {
        ui_reply(t, u,
                 u->view == UI_FILEAUDIT    ? MSG_VAUDIT_HINT
                 : u->view == UI_FILEBOARDS ? MSG_VBOARDS_HINT
                                            : MSG_VCATEGORIES_HINT,
                 0, 0);
        if (u->next && !ui_render_reply(t, MSG_NEXT_PAGE, &(UiReplyData){.next = u->next})) {
            ui_append(t, "%s\r\n", ui_text(u, MSG_NEXT_PAGE));
        }
        return;
    }
    MessageId action = u->view == UI_BOARDS                                ? MSG_SELECT_BOARD
                       : (u->view == UI_MEMBERS || u->view == UI_PROFILES) ? MSG_MEMBER_SELECT
                       : u->view == UI_AUDIT                               ? MSG_AUDIT_SELECT
                       : u->view == UI_FILES                               ? MSG_FILE_SELECT
                                                                           : MSG_READ_ARTICLE;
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
