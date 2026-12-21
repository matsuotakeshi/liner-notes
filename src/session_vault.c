#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "vault_types.h"
#include "session_internal.h"
#include "session_display.h"
#include "menu.h"
#include "chat.h"
#include "date_display.h"
#include "vault_commands.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

int session_display_vault_detail(Session *s, const VaultQueryDetail *detail, int ansi, char *text,
                                 size_t capacity) {
    const VaultEntry *file = &detail->entry;
    char hash[65];
    vault_hex(file->sha256, hash);
    const DisplayListRow row = {.id = file->id,
                                .size = file->size,
                                .title = file->name,
                                .author = file->publisher,
                                .description = file->description,
                                .category = *file->category ? file->category : "-",
                                .protocol = detail->protocol,
                                .ascii = file->ascii,
                                .sha256 = hash};
    return session_display_render_menu(s, DISPLAY_FILE_DETAIL, &(DisplayMenuView){.row = &row},
                                       ansi, text, capacity);
}

static DisplayScreen audit_action_label(char action) {
    switch (action) {
    case 'F':
        return DISPLAY_GUIDE_RT_HISTORY_VDELETE;
    case 'B':
        return DISPLAY_GUIDE_RT_HISTORY_VPOLICY;
    case 'E':
        return DISPLAY_GUIDE_RT_HISTORY_VEDIT;
    case 'S':
        return DISPLAY_GUIDE_RT_HISTORY_VRESTORE;
    case 'A':
        return DISPLAY_GUIDE_RT_HISTORY_VIMPORT;
    case 'C':
        return DISPLAY_GUIDE_RT_HISTORY_VCATEGORY;
    case 'R':
        return DISPLAY_GUIDE_RT_HISTORY_VRESERVE;
    case 'P':
        return DISPLAY_GUIDE_RT_HISTORY_VPUBLISH;
    case 'X':
        return DISPLAY_GUIDE_RT_HISTORY_VCANCEL;
    case 'Q':
        return DISPLAY_GUIDE_RT_HISTORY_TRANSFER;
    default:
        return DISPLAY_GUIDE_RT_HISTORY_VHIDE;
    }
}

/* Row fields borrow these buffers until the whole catalog has been rendered. */
typedef struct {
    char dates[DISPLAY_LIST_MAX][80];
    char actions[DISPLAY_LIST_MAX][80];
    char unknown_actor[80], empty[80];
} VaultAuditLabels;

static int vault_audit_rows(Session *s, const VaultQueryAudit *audit, VaultAuditLabels *labels,
                            DisplayListRow *rows) {
    labels->unknown_actor[0] = labels->empty[0] = 0;
    for (size_t i = 0; i < audit->count; i++) {
        const VaultEvent *event = &audit->rows[i];
        int category = event->action == 'C', protocol = event->action == 'Q';
        int changed = category || protocol;
        int unknown = !strcmp(event->actor, "unknown");
        if (!session_display_label(s, audit_action_label(event->action), labels->actions[i],
                                   sizeof(labels->actions[i]))) {
            return 0;
        }
        if (!date_display_local(event->at, labels->dates[i], sizeof(labels->dates[i])) &&
            !session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_UNKNOWN_DATE, labels->dates[i],
                                   sizeof(labels->dates[i]))) {
            return 0;
        }
        if (unknown && !*labels->unknown_actor &&
            !session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_UNKNOWN_ACTOR, labels->unknown_actor,
                                   sizeof(labels->unknown_actor))) {
            return 0;
        }
        if ((!changed || !*event->before || !*event->after) && !*labels->empty &&
            !session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_EMPTY, labels->empty,
                                   sizeof(labels->empty))) {
            return 0;
        }
        rows[i] =
            (DisplayListRow){.number = event->sequence,
                             .id = event->file,
                             .action_label = labels->actions[i],
                             .date = labels->dates[i],
                             .author = unknown ? labels->unknown_actor : event->actor,
                             .category_changed = category,
                             .protocol_changed = protocol,
                             .before = changed && *event->before ? event->before : labels->empty,
                             .after = changed && *event->after ? event->after : labels->empty};
    }
    return 1;
}

static int vault_catalog_display(Session *s, const OperationPage *page, int paginate, char *text,
                                 size_t capacity) {
    Ui *ui = &rtbbs(s)->presentation.ui;
    int view;
    DisplayListKind kind;
    uint32_t next;
    size_t count;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    VaultAuditLabels labels;
    switch (page->kind) {
    case OPERATION_PAGE_FILE_BOARDS: {
        const VaultQueryBoards *boards = &page->data.file_boards;
        view = UI_FILEBOARDS;
        kind = DISPLAY_VAULT_BOARD_ROWS;
        count = boards->count;
        next = boards->next;
        for (size_t i = 0; i < count; i++) {
            const VaultBoard *board = &boards->rows[i];
            rows[i] = (DisplayListRow){.title = *board->name ? board->name : "-",
                                       .description = board->display,
                                       .writable = board->can_upload};
        }
        break;
    }
    case OPERATION_PAGE_FILE_CATEGORIES: {
        const VaultQueryCategories *categories = &page->data.file_categories;
        view = UI_FILECATEGORIES;
        kind = DISPLAY_VAULT_CATEGORY_ROWS;
        count = categories->count;
        next = categories->next;
        for (size_t i = 0; i < count; i++) {
            const VaultCategory *category = &categories->rows[i];
            rows[i] = (DisplayListRow){.title = *category->name ? category->name : "-",
                                       .file_count = category->count};
        }
        break;
    }
    case OPERATION_PAGE_FILE_AUDIT: {
        const VaultQueryAudit *audit = &page->data.file_audit;
        view = UI_FILEAUDIT;
        kind = DISPLAY_VAULT_EVENT_ROWS;
        count = audit->count;
        next = audit->next;
        if (!vault_audit_rows(s, audit, &labels, rows)) {
            return 0;
        }
        break;
    }
    default:
        return 0;
    }
    if (!session_display_render_list(s, kind, (DisplayListView){.next = next, .show_footer = 1},
                                     rows, count, !paginate, text, capacity)) {
        return 0;
    }
    ui->view = view;
    ui->next = next;
    return 1;
}

static int render_vault_board(Session *s, const VaultBoard *board, int extended, char *text,
                              size_t capacity) {
    DisplayMenuView menu = {.vault_board = board, .vault_board_extended = extended};
    if (!session_display_render_menu(s, DISPLAY_VAULT_SETTINGS, &menu, 1, text, capacity)) {
        return 0;
    }
    if (!menu.vault_board_extended) {
        return 1;
    }
    /* Board guides are content, independent of the two templates. */
    size_t used = strlen(text), guide_length = strlen(board->info);
    if (guide_length >= capacity - used) {
        return 0;
    }
    memcpy(text + used, board->info, guide_length);
    used += guide_length;
    return session_display_render_menu(s, DISPLAY_VAULT_OPTIONS, &menu, 1, text + used,
                                       capacity - used);
}

static int render_vault_text(Session *s, const OperationFileText *file, int ansi, char *text,
                             size_t capacity) {
    DisplayListRow row = {.id = file->id, .number = file->offset};
    DisplayMenuView view = {.row = &row, .list = {.next = file->next}};
    if (!session_display_render_menu(s, DISPLAY_GUIDE_RT_FILE_TEXT_HEADING, &view, ansi, text,
                                     capacity)) {
        return 0;
    }
    size_t used = strlen(text);
    if (file->size > sizeof(file->text) || capacity - used < file->size + 3) {
        return 0;
    }
    /* The sanitized file contents are data, never a display resource. */
    memcpy(text + used, file->text, file->size);
    used += file->size;
    memcpy(text + used, "\r\n", 3);
    used += 2;
    return !file->next || session_display_render_menu(s, DISPLAY_BOARD_HISTORY_FOOTER, &view, ansi,
                                                      text + used, capacity - used);
}

int session_rtbbs_vault_display(Session *s, const OperationPage *page) {
    if (!session_rtbbs_display_available(s)) {
        return 0;
    }
    Ui *ui = &rtbbs(s)->presentation.ui;
    int paginate = rtbbs(s)->presentation.pager_enabled && !rtbbs(s)->reading.reader.automatic;
    char text[DISPLAY_OUTPUT_MAX];
    if (page->kind == OPERATION_PAGE_FILE_BOARD_INFO) {
        /* This screen precedes child navigation and has no retained pager. */
        paginate = 0;
        if (!render_vault_board(s, &page->data.file_board_info.board,
                                page->data.file_board_info.extended, text, sizeof(text))) {
            goto unavailable;
        }
    } else if (page->kind == OPERATION_PAGE_FILE_TEXT) {
        if (!render_vault_text(s, &page->data.file_text, !paginate, text, sizeof(text))) {
            return 0;
        }
    } else if (page->kind == OPERATION_PAGE_FILE_DETAIL) {
        if (!session_display_vault_detail(s, &page->data.file_detail, !paginate, text,
                                          sizeof(text))) {
            return 0;
        }
        if (ui->view != UI_FILES) {
            ui->view = UI_FILES;
            ui->next = 0;
            ui->file_mode = VAULT_LIST_ALL;
        }
    } else if (page->kind == OPERATION_PAGE_FILES) {
        const VaultQueryFiles *data = &page->data.files;
        VaultListingKind mode = page->vault.kind;
        DisplayListRow rows[DISPLAY_LIST_MAX];
        session_display_vault_rows(data, rows);
        DisplayListView view = {.query = page->vault.argument,
                                .search = mode == VAULT_LIST_SEARCH,
                                .scoped = mode == VAULT_LIST_SCOPE,
                                .news = mode == VAULT_LIST_NEWS,
                                .next = data->next,
                                .show_footer = 1};
        if (!session_display_render_list(s, DISPLAY_FILE_ROWS, view, rows, data->count, !paginate,
                                         text, sizeof(text))) {
            return 0;
        }
        ui->view = UI_FILES;
        ui->next = data->next;
        ui->file_mode = mode;
        snprintf(ui->file_query, sizeof(ui->file_query), "%s", page->vault.argument);
    } else if (!vault_catalog_display(s, page, paginate, text, sizeof(text))) {
        if (page->kind == OPERATION_PAGE_FILE_AUDIT) {
            goto unavailable;
        }
        return 0;
    }
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
unavailable:
    session_display_unavailable(s);
    return 1;
}

static int render_children(Session *s, const OperationPage *page) {
    if (page->kind != OPERATION_PAGE_FILE_CHILDREN || !session_rtbbs_display_available(s)) {
        return 0;
    }
    const VaultQueryChildren *children = &page->data.file_children;
    DisplayListRow rows[DISPLAY_DIRECTORY_MAX];
    for (size_t i = 0; i < children->count; i++) {
        const VaultQueryChild *child = &children->rows[i];
        rows[i] = (DisplayListRow){
            .number = (unsigned)i + 1, .title = child->name, .description = child->display};
    }
    DisplayListView view = {.path = page->vault.argument, .next = children->next, .show_footer = 1};
    return session_display_emit_list(s, DISPLAY_DIRECTORY_ROWS, view, rows, children->count);
}

typedef enum {
    VAULT_OPTIONAL_NUMBER,
    VAULT_NUMBER,
    VAULT_CONFIRM,
    VAULT_DESCRIPTION,
    VAULT_TEXT,
    VAULT_NUMBER_TEXT
} VaultArguments;

typedef struct {
    const char *name;
    int action;
    VaultArguments arguments;
    int display;
} VaultCommand;

/* A bare name belongs to this handler only for the four optional cursors.
 * An explicit space always starts an argument, even when followed by NUL. */
static const VaultCommand *vault_command(const char *line, const char **argument) {
    static const VaultCommand commands[] = {
        {"FILES", VAULT_CMD_LIST, VAULT_OPTIONAL_NUMBER, 1},
        {"FILEBOARDS", VAULT_CMD_BOARDS, VAULT_OPTIONAL_NUMBER, 1},
        {"FILECATEGORIES", VAULT_CMD_CATEGORIES, VAULT_OPTIONAL_NUMBER, 1},
        {"FILEAUDIT", VAULT_CMD_AUDIT, VAULT_OPTIONAL_NUMBER, 1},
        {"FILE", VAULT_CMD_INFO, VAULT_NUMBER, 1},
        {"FILENEWS", VAULT_CMD_NEWS, VAULT_TEXT, 1},
        {"FILENEWSFROM", VAULT_CMD_NEWS, VAULT_NUMBER_TEXT, 1},
        {"FILESEARCH", VAULT_CMD_SEARCH, VAULT_TEXT, 1},
        {"FILESEARCHFROM", VAULT_CMD_SEARCH, VAULT_NUMBER_TEXT, 1},
        {"FILESIN", VAULT_CMD_IN, VAULT_TEXT, 1},
        {"FILESINFROM", VAULT_CMD_IN, VAULT_NUMBER_TEXT, 1},
        {"FILECATEGORY", VAULT_CMD_CATEGORY, VAULT_NUMBER_TEXT, 0},
        {"FILEDESC", VAULT_CMD_DESCRIPTION, VAULT_DESCRIPTION, 0},
        {"FILEHIDE", VAULT_CMD_HIDE, VAULT_CONFIRM, 0},
        {"FILERESTORE", VAULT_CMD_RESTORE, VAULT_CONFIRM, 0},
        {"FILEDELETE", VAULT_CMD_DELETE, VAULT_CONFIRM, 0},
    };
    if (strncmp(line, "FILE", 4)) {
        return NULL;
    }
    const char *space = strchr(line, ' ');
    size_t length = space ? (size_t)(space - line) : strlen(line);
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const VaultCommand *command = &commands[i];
        if (!space && command->arguments != VAULT_OPTIONAL_NUMBER) {
            continue;
        }
        if (strlen(command->name) == length && !memcmp(line, command->name, length)) {
            *argument = space ? space + 1 : NULL;
            return command;
        }
    }
    return NULL;
}

static int parse_vault_text(BoardRequest *q, const char *text) {
    int query = q->action == VAULT_CMD_SEARCH || q->action == VAULT_CMD_NEWS;
    size_t limit = query ? 129u : VAULT_CATEGORY_BYTES;
    if (!*text || strlen(text) > limit || !session_impl_safe_text(text)) {
        return 0;
    }
    strcpy(query ? q->body : q->title, text);
    return 1;
}

static int parse_vault_description(BoardRequest *q, const char *tail) {
    if (!*tail) {
        return 1;
    }
    if (*tail != ' ') {
        return 0;
    }
    const char *text = tail + 1;
    if (strlen(text) > 240 || (*text && !session_impl_safe_text(text))) {
        return 0;
    }
    strcpy(q->body, text);
    return 1;
}

static int parse_vault_arguments(BoardRequest *q, VaultArguments kind, const char *argument) {
    if (!argument) {
        return kind == VAULT_OPTIONAL_NUMBER;
    }
    if (kind == VAULT_TEXT) {
        return parse_vault_text(q, argument);
    }
    const char *tail = NULL;
    if (!session_impl_number_arg(argument, &q->number, &tail) || q->number > VAULT_ID_MAX) {
        return 0;
    }
    switch (kind) {
    case VAULT_OPTIONAL_NUMBER:
    case VAULT_NUMBER:
        return !*tail;
    case VAULT_CONFIRM:
        return !strcmp(tail, " CONFIRM");
    case VAULT_DESCRIPTION:
        return parse_vault_description(q, tail);
    case VAULT_NUMBER_TEXT:
        return *tail == ' ' && parse_vault_text(q, tail + 1);
    default:
        return 0;
    }
}

int session_impl_vault_command(Session *s, char *line) {
    const char *argument = NULL;
    const VaultCommand *command = vault_command(line, &argument);
    if (!command) {
        return 0;
    }
    if (!s->core.board_enabled) {
        session_impl_emit(s, "ERR no board\r\n");
        return 1;
    }
    BoardRequest q = {.op = 'Y', .action = command->action};
    if (!parse_vault_arguments(&q, command->arguments, argument)) {
        session_impl_emit(s, "ERR vault syntax\r\n");
    } else if (command->display) {
        session_rtbbs_submit_display(s, &q);
    } else {
        session_impl_submit(s, &q);
    }
    return 1;
}

int session_impl_vault_children_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    const OperationFeedback *feedback = &completion->feedback;
    if (!feedback->file_children) {
        return 0;
    }
    VaultNavigation *vault = &rtbbs(s)->files.vault;
    vault_children_begin(vault);
    size_t capacity = sizeof(feedback->children) / sizeof(feedback->children[0]);
    for (unsigned i = 0; i < feedback->child_count && i < capacity; i++) {
        vault_children_row(vault, i + 1, feedback->children[i]);
    }
    vault->next = feedback->child_next;
    if (!render_children(s, &completion->page)) {
        session_impl_queue_text(s, completion->text);
    }
    session_impl_prompt(s);
    return 1;
}

static int copy_receipt(Session *s, const OperationFeedback *feedback) {
    if (!feedback->file_copied || !session_rtbbs_display_available(s))
        return 0;
    const DisplayListRow row = {.id = feedback->copied_destination,
                                .parent = feedback->copied_source};
    session_display_menu_or_notice(s, DISPLAY_RTBBS_FILE_COPIED, &(DisplayMenuView){.row = &row});
    return 1;
}

int session_impl_batch_copy_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    SessionFiles *files = &rtbbs(s)->files;
    if (!files->batch_copying) {
        return 0;
    }
    if (!copy_receipt(s, &completion->feedback)) {
        session_impl_queue_text(s, completion->text);
    }
    /* Keep the current item retryable on failure. */
    uint32_t next = completion->feedback.file_copied ? batch_copy_complete(&files->batch) : 0;
    if (!next) {
        files->batch_copying = 0;
        session_impl_prompt(s);
        return 1;
    }
    BoardRequest q = {.op = 'Y', .action = VAULT_CMD_COPY, .number = next};
    strcpy(q.body, files->batch.copy_path);
    session_impl_submit(s, &q);
    return 1;
}

static void change_receipt(Session *s, const OperationFeedback *feedback) {
    static const DisplayScreen receipts[] = {
        [VAULT_CMD_DESCRIPTION] = DISPLAY_GUIDE_RT_FILE_DESCRIPTION,
        [VAULT_CMD_RENAME] = DISPLAY_GUIDE_RT_FILE_RENAME,
        [VAULT_CMD_OWNER] = DISPLAY_GUIDE_RT_FILE_OWNER,
        [VAULT_CMD_ASCII] = DISPLAY_GUIDE_RT_FILE_ASCII,
        [VAULT_CMD_CATEGORY] = DISPLAY_GUIDE_RT_FILE_CATEGORY,
        [VAULT_CMD_HIDE] = DISPLAY_GUIDE_RT_FILE_HIDE,
        [VAULT_CMD_RESTORE] = DISPLAY_GUIDE_RT_FILE_RESTORE,
        [VAULT_CMD_DELETE] = DISPLAY_GUIDE_RT_FILE_DELETE,
    };
    unsigned action = (unsigned)feedback->changed_file_action;
    const DisplayListRow row = {.id = feedback->changed_file_id};
    if (action < sizeof(receipts) / sizeof(*receipts) && receipts[action]) {
        session_display_menu_or_notice(s, receipts[action], &(DisplayMenuView){.row = &row});
    } else {
        session_display_unavailable(s);
    }
}

static void show_batch_match(Session *s, const OperationFeedback *feedback) {
    BatchIds selected = {.count = feedback->count};
    memcpy(selected.ids, feedback->ids, sizeof(selected.ids));
    batch_replace(&rtbbs(s)->files.batch, &selected);
    char ids[192], text[384];
    if (!batch_format_ids(&selected, ids, sizeof(ids))) {
        session_abort(s);
        return;
    }
    if (!session_rtbbs_batch_display(s, ids, 0)) {
        snprintf(text, sizeof(text),
                 rtbbs(s)->presentation.ui.enabled
                     ? ui_text(&rtbbs(s)->presentation.ui, MSG_BATCH_LIST)
                     : "BATCH %u %s\r\n",
                 rtbbs(s)->files.batch.count, *ids ? ids : "-");
        session_impl_queue_text(s, text);
    }
    session_impl_prompt(s);
}

static void edit_board_guide(Session *s, const BoardResult *completion) {
    SessionEditor *editor = &rtbbs(s)->editor;
    memset(&editor->draft, 0, sizeof(editor->draft));
    editor->draft.op = 'Y';
    editor->draft.action = VAULT_CMD_BOARDGUIDE;
    snprintf(editor->draft.title, sizeof(editor->draft.title), "%s", completion->draft_title);
    snprintf(editor->draft.body, sizeof(editor->draft.body), "%s", completion->draft_body);
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_FILE_BOARD_GUIDE_EDIT, NULL);
    } else {
        session_impl_queue_text(s, rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                                       ? "ファイルボード案内文を編集します。/SAVE で保存。\r\n"
                                       : "Edit file-board guide. /SAVE to save.\r\n");
    }
    editor->editing = 1;
    editor->editor_input = 0;
    editor->editor_at = 1;
    session_impl_undo_clear(s);
}

static void finish_vault_edit(SessionEditor *editor) {
    if (!editor->editing || editor->draft.op != 'Y') {
        return;
    }
    editor->editing = 0;
    editor->editor_upload = 0;
    editor->editor_confirm = 0;
    editor->editor_upload_question = 0;
    memset(&editor->draft, 0, sizeof(editor->draft));
}

int session_impl_vault_edit_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    const OperationFeedback *feedback = &completion->feedback;
    if (feedback->changed_file_action && session_rtbbs_display_available(s)) {
        change_receipt(s, feedback);
        session_impl_prompt(s);
        return 1;
    }
    if (copy_receipt(s, feedback)) {
        session_impl_prompt(s);
        return 1;
    }
    if (feedback->batch_match) {
        show_batch_match(s, feedback);
        return 1;
    }
    if (feedback->file_guide) {
        edit_board_guide(s, completion);
        session_impl_prompt(s);
        return 1;
    }
    /* Finishing an edit alone leaves the worker's normal reply to the caller. */
    if (feedback->file_updated) {
        finish_vault_edit(&rtbbs(s)->editor);
    }
    if (feedback->file_board_updated && session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_VAULT_UPDATED, NULL);
        session_impl_prompt(s);
        return 1;
    }
    return 0;
}
