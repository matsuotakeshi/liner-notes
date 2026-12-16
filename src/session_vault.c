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

static int vault_catalog_display(Session *s, const OperationPage *page, int paginate, char *text,
                                 size_t capacity) {
    Ui *ui = &rtbbs(s)->presentation.ui;
    int view;
    DisplayListKind kind;
    uint32_t next;
    size_t count;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][80], labels[DISPLAY_LIST_MAX][80], unknown_actor[80] = "",
                                                                    empty[80] = "";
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
        for (size_t i = 0; i < count; i++) {
            const VaultEvent *event = &audit->rows[i];
            int category = event->action == 'C', protocol = event->action == 'Q';
            int unknown = !strcmp(event->actor, "unknown");
            if (!session_display_label(s, audit_action_label(event->action), labels[i],
                                       sizeof(labels[i])) ||
                (!date_display_local(event->at, dates[i], sizeof(dates[i])) &&
                 !session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_UNKNOWN_DATE, dates[i],
                                        sizeof(dates[i]))) ||
                (unknown && !*unknown_actor &&
                 !session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_UNKNOWN_ACTOR, unknown_actor,
                                        sizeof(unknown_actor))) ||
                (((!category && !protocol) || !*event->before || !*event->after) && !*empty &&
                 !session_display_label(s, DISPLAY_GUIDE_RT_HISTORY_EMPTY, empty, sizeof(empty))))
                return 0;
            rows[i] = (DisplayListRow){
                .number = event->sequence,
                .id = event->file,
                .action_label = labels[i],
                .date = dates[i],
                .author = unknown ? unknown_actor : event->actor,
                .category_changed = category,
                .protocol_changed = protocol,
                .before = (category || protocol) && *event->before ? event->before : empty,
                .after = (category || protocol) && *event->after ? event->after : empty};
        }
        break;
    }
    default:
        return 0;
    }
    if (!session_display_render_list(s, kind, (DisplayListView){.next = next, .show_footer = 1},
                                     rows, count, !paginate, text, capacity))
        return 0;
    ui->view = view;
    ui->next = next;
    return 1;
}

int session_rtbbs_vault_display(Session *s, const OperationPage *page) {
    if (!session_rtbbs_display_available(s))
        return 0;
    Ui *ui = &rtbbs(s)->presentation.ui;
    int paginate = rtbbs(s)->presentation.pager_enabled && !rtbbs(s)->reading.reader.automatic;
    char text[DISPLAY_OUTPUT_MAX];
    if (page->kind == OPERATION_PAGE_FILE_BOARD_INFO) {
        /* This screen precedes child navigation and has no retained pager. */
        paginate = 0;
        const VaultBoard *board = &page->data.file_board_info.board;
        DisplayMenuView menu = {.vault_board = board,
                                .vault_board_extended = page->data.file_board_info.extended};
        if (!session_display_render_menu(s, DISPLAY_VAULT_SETTINGS, &menu, !paginate, text,
                                         sizeof(text)))
            goto unavailable;
        if (menu.vault_board_extended) {
            size_t used = strlen(text), guide_length = strlen(board->info);
            if (guide_length >= sizeof(text) - used)
                goto unavailable;
            /* Board guides are content, independent of the two templates. */
            memcpy(text + used, board->info, guide_length);
            used += guide_length;
            if (!session_display_render_menu(s, DISPLAY_VAULT_OPTIONS, &menu, !paginate,
                                             text + used, sizeof(text) - used))
                goto unavailable;
        }
    } else if (page->kind == OPERATION_PAGE_FILE_TEXT) {
        const OperationFileText *file = &page->data.file_text;
        DisplayListRow row = {.id = file->id, .number = file->offset};
        DisplayMenuView view = {.row = &row, .list = {.next = file->next}};
        if (!session_display_render_menu(s, DISPLAY_GUIDE_RT_FILE_TEXT_HEADING, &view, !paginate,
                                         text, sizeof(text)))
            return 0;
        size_t used = strlen(text);
        if (file->size > sizeof(file->text) || sizeof(text) - used < file->size + 3)
            return 0;
        /* The sanitized file contents are data, never a display resource. */
        memcpy(text + used, file->text, file->size);
        used += file->size;
        memcpy(text + used, "\r\n", 3);
        used += 2;
        if (file->next && !session_display_render_menu(s, DISPLAY_BOARD_HISTORY_FOOTER, &view,
                                                       !paginate, text + used, sizeof(text) - used))
            return 0;
    } else if (page->kind == OPERATION_PAGE_FILE_DETAIL) {
        if (!session_display_vault_detail(s, &page->data.file_detail, !paginate, text,
                                          sizeof(text)))
            return 0;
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
                                         text, sizeof(text)))
            return 0;
        ui->view = UI_FILES;
        ui->next = data->next;
        ui->file_mode = mode;
        snprintf(ui->file_query, sizeof(ui->file_query), "%s", page->vault.argument);
    } else if (!vault_catalog_display(s, page, paginate, text, sizeof(text))) {
        if (page->kind != OPERATION_PAGE_FILE_AUDIT)
            return 0;
        session_display_unavailable(s);
        return 1;
    }
    session_rtbbs_queue_display(s, text, paginate);
    return 1;
unavailable:
    session_display_unavailable(s);
    return 1;
}

static int render_children(Session *s, const OperationPage *page) {
    if (page->kind != OPERATION_PAGE_FILE_CHILDREN || !session_rtbbs_display_available(s))
        return 0;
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

int session_impl_vault_command(Session *s, char *line) {
    if (!strcmp(line, "FILES") || !strncmp(line, "FILES ", 6) || !strncmp(line, "FILE ", 5) ||
        !strncmp(line, "FILEDESC ", 9) || !strncmp(line, "FILERESTORE ", 12) ||
        !strncmp(line, "FILENEWS ", 9) || !strncmp(line, "FILENEWSFROM ", 13) ||
        !strncmp(line, "FILEDELETE ", 11) || !strncmp(line, "FILEHIDE ", 9) ||
        !strncmp(line, "FILESEARCH ", 11) || !strncmp(line, "FILESEARCHFROM ", 15) ||
        !strncmp(line, "FILESIN ", 8) || !strncmp(line, "FILESINFROM ", 12) ||
        !strncmp(line, "FILECATEGORY ", 13) || !strcmp(line, "FILECATEGORIES") ||
        !strncmp(line, "FILECATEGORIES ", 15) || !strcmp(line, "FILEBOARDS") ||
        !strncmp(line, "FILEBOARDS ", 11) || !strcmp(line, "FILEAUDIT") ||
        !strncmp(line, "FILEAUDIT ", 10)) {
        if (!s->core.board_enabled) {
            session_impl_emit(s, "ERR no board\r\n");
            return 1;
        }
        BoardRequest q = {0};
        q.op = 'Y';
        const char *tail = NULL, *argument = NULL;
        if (!strncmp(line, "FILEDELETE ", 11)) {
            q.action = VAULT_CMD_DELETE;
            if (!session_impl_number_arg(line + 11, &q.number, &tail) || strcmp(tail, " CONFIRM"))
                goto vault_syntax;
        } else if (!strncmp(line, "FILEDESC ", 9)) {
            q.action = VAULT_CMD_DESCRIPTION;
            if (!session_impl_number_arg(line + 9, &q.number, &tail) || (*tail && *tail != ' '))
                goto vault_syntax;
            const char *text = *tail ? tail + 1 : "";
            if (strlen(text) > 240 || (*text && !session_impl_safe_text(text)))
                goto vault_syntax;
            strcpy(q.body, text);
        } else if (!strncmp(line, "FILERESTORE ", 12)) {
            q.action = VAULT_CMD_RESTORE;
            if (!session_impl_number_arg(line + 12, &q.number, &tail) || strcmp(tail, " CONFIRM"))
                goto vault_syntax;
        } else if (!strncmp(line, "FILENEWS", 8)) {
            q.action = VAULT_CMD_NEWS;
            if (!strncmp(line + 8, "FROM ", 5)) {
                if (!session_impl_number_arg(line + 13, &q.number, &tail) || *tail != ' ')
                    goto vault_syntax;
                argument = tail + 1;
            } else
                argument = line + 9;
        } else if (!strncmp(line, "FILESEARCH", 10) || !strncmp(line, "FILESIN", 7)) {
            int search = !strncmp(line, "FILESEARCH", 10), length = search ? 10 : 7;
            q.action = search ? VAULT_CMD_SEARCH : VAULT_CMD_IN;
            if (!strncmp(line + length, "FROM ", 5)) {
                if (!session_impl_number_arg(line + length + 5, &q.number, &tail) || *tail != ' ')
                    goto vault_syntax;
                argument = tail + 1;
            } else
                argument = line + length + 1;
        } else if (!strncmp(line, "FILECATEGORY ", 13)) {
            q.action = VAULT_CMD_CATEGORY;
            if (!session_impl_number_arg(line + 13, &q.number, &tail) || *tail != ' ')
                goto vault_syntax;
            argument = tail + 1;
        } else if (!strncmp(line, "FILEBOARDS", 10)) {
            q.action = VAULT_CMD_BOARDS;
            if (line[10] && (!session_impl_number_arg(line + 11, &q.number, &tail) || *tail))
                goto vault_syntax;
        } else if (!strncmp(line, "FILECATEGORIES", 14) || !strncmp(line, "FILEAUDIT", 9) ||
                   !strncmp(line, "FILES", 5)) {
            int length = !strncmp(line, "FILECATEGORIES", 14) ? 14
                         : !strncmp(line, "FILEAUDIT", 9)     ? 9
                                                              : 5;
            q.action = length == 14  ? VAULT_CMD_CATEGORIES
                       : length == 9 ? VAULT_CMD_AUDIT
                                     : VAULT_CMD_LIST;
            if (line[length] &&
                (!session_impl_number_arg(line + length + 1, &q.number, &tail) || *tail))
                goto vault_syntax;
        } else if (!strncmp(line, "FILEHIDE ", 9)) {
            q.action = VAULT_CMD_HIDE;
            if (!session_impl_number_arg(line + 9, &q.number, &tail) || strcmp(tail, " CONFIRM"))
                goto vault_syntax;
        } else {
            q.action = VAULT_CMD_INFO;
            if (!session_impl_number_arg(line + 5, &q.number, &tail) || *tail)
                goto vault_syntax;
        }
        if (q.number > (q.action == VAULT_CMD_AUDIT ? VAULT_ID_MAX : VAULT_ID_MAX))
            goto vault_syntax;
        if (argument) {
            if (!*argument ||
                strlen(argument) >
                    ((q.action == VAULT_CMD_SEARCH || q.action == VAULT_CMD_NEWS) ? 129u : 48u) ||
                !session_impl_safe_text(argument))
                goto vault_syntax;
            if (q.action == VAULT_CMD_SEARCH || q.action == VAULT_CMD_NEWS)
                strcpy(q.body, argument);
            else
                strcpy(q.title, argument);
        }
        if (q.action == VAULT_CMD_LIST || q.action == VAULT_CMD_SEARCH ||
            q.action == VAULT_CMD_IN || q.action == VAULT_CMD_NEWS || q.action == VAULT_CMD_INFO ||
            q.action == VAULT_CMD_BOARDS || q.action == VAULT_CMD_CATEGORIES ||
            q.action == VAULT_CMD_AUDIT)
            session_rtbbs_submit_display(s, &q);
        else
            session_impl_submit(s, &q);
        return 1;
    vault_syntax:
        session_impl_emit(s, "ERR vault syntax\r\n");
        return 1;
    }

    return 0;
}

int session_impl_vault_children_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->feedback.file_children) {
        vault_children_begin(&rtbbs(s)->files.vault);
        for (unsigned i = 0; i < completion->feedback.child_count && i < 16; i++)
            vault_children_row(&rtbbs(s)->files.vault, i + 1, completion->feedback.children[i]);
        rtbbs(s)->files.vault.next = completion->feedback.child_next;
        if (!render_children(s, &completion->page))
            session_impl_queue_text(s, completion->text);
        session_impl_prompt(s);
        return 1;
    }

    return 0;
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
    if (rtbbs(s)->files.batch_copying) {
        if (!copy_receipt(s, &completion->feedback))
            session_impl_queue_text(s, completion->text);
        if (!completion->feedback.file_copied) {
            rtbbs(s)->files.batch_copying = 0;
            session_impl_prompt(s);
            return 1;
        }
        uint32_t next = batch_copy_complete(&rtbbs(s)->files.batch);
        if (next) {
            BoardRequest q = {0};
            q.op = 'Y';
            q.action = VAULT_CMD_COPY;
            q.number = next;
            strcpy(q.body, rtbbs(s)->files.batch.copy_path);
            session_impl_submit(s, &q);
        } else {
            rtbbs(s)->files.batch_copying = 0;
            session_impl_prompt(s);
        }
        return 1;
    }

    return 0;
}

int session_impl_vault_edit_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    if (completion->feedback.changed_file_action && session_rtbbs_display_available(s)) {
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
        unsigned action = (unsigned)completion->feedback.changed_file_action;
        const DisplayListRow row = {.id = completion->feedback.changed_file_id};
        if (action < sizeof(receipts) / sizeof(*receipts) && receipts[action])
            session_display_menu_or_notice(s, receipts[action], &(DisplayMenuView){.row = &row});
        else
            session_display_unavailable(s);
        session_impl_prompt(s);
        return 1;
    }
    if (copy_receipt(s, &completion->feedback)) {
        session_impl_prompt(s);
        return 1;
    }
    if (completion->feedback.batch_match) {
        BatchIds selected = {.count = completion->feedback.count};
        memcpy(selected.ids, completion->feedback.ids, sizeof(selected.ids));
        batch_replace(&rtbbs(s)->files.batch, &selected);
        char ids[192], text[384];
        if (!batch_format_ids(&selected, ids, sizeof(ids))) {
            session_abort(s);
            return 1;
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
        return 1;
    }
    if (completion->feedback.file_guide) {
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
        rtbbs(s)->editor.draft.op = 'Y';
        rtbbs(s)->editor.draft.action = VAULT_CMD_BOARDGUIDE;
        snprintf(rtbbs(s)->editor.draft.title, sizeof(rtbbs(s)->editor.draft.title), "%s",
                 completion->draft_title);
        snprintf(rtbbs(s)->editor.draft.body, sizeof(rtbbs(s)->editor.draft.body), "%s",
                 completion->draft_body);
        if (session_rtbbs_display_available(s))
            session_display_menu_or_notice(s, DISPLAY_FILE_BOARD_GUIDE_EDIT, NULL);
        else
            session_impl_queue_text(s, rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                                           ? "ファイルボード案内文を編集します。/SAVE で保存。\r\n"
                                           : "Edit file-board guide. /SAVE to save.\r\n");
        rtbbs(s)->editor.editing = 1;
        rtbbs(s)->editor.editor_input = 0;
        rtbbs(s)->editor.editor_at = 1;
        session_impl_undo_clear(s);
        session_impl_prompt(s);
        return 1;
    }

    if (rtbbs(s)->editor.editing && rtbbs(s)->editor.draft.op == 'Y' &&
        completion->feedback.file_updated) {
        rtbbs(s)->editor.editing = 0;
        rtbbs(s)->editor.editor_upload = rtbbs(s)->editor.editor_confirm =
            rtbbs(s)->editor.editor_upload_question = 0;
        memset(&rtbbs(s)->editor.draft, 0, sizeof(rtbbs(s)->editor.draft));
    }

    if (completion->feedback.file_board_updated && session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_VAULT_UPDATED, NULL);
        session_impl_prompt(s);
        return 1;
    }
    return 0;
}
