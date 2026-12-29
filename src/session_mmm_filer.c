#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "vault_board_path.h"
#include "session_big_model.h"
#include "session_erika_k.h"
#include "vault_commands.h"
#include "batch_protocol.h"
#include "command_word.h"
#include "runtime_limits.h"
#include "zmodem_host.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>

/* Keep navigation requests and their result handlers together. A request
 * can name a destination before the directory result commits the path. */
static const char *vault_path(const char *path) {
    return *path ? path : "-";
}

/* The path can be a validated destination not yet committed to the UI. */
static int submit_listing(Session *s, int action, uint32_t cursor, const char *path,
                          const char *filter) {
    OperationRequest *q = mmm_request(s, 'Y');
    if (!q) {
        return 0;
    }
    q->action = action;
    q->number = cursor;
    if (filter) {
        snprintf(q->body, sizeof(q->body), "%s|%s", vault_path(path), filter);
    } else {
        strcpy(q->title, vault_path(path));
    }
    return mmm_submit(s, q, JOB_FILES);
}

int mmm_submit_file_page(Session *s, uint32_t cursor, const char *filter) {
    const MmmUi *m = mmm_view(s);
    return submit_listing(s, m->file_action, cursor, m->file_path, filter);
}

int mmm_select_file_news(Session *s, const char *date) {
    uint64_t stamp;
    if (!date_filter(date, &stamp)) {
        return 0;
    }
    MmmUi *m = mmm_state(s);
    memmove(m->file_filter, date, strlen(date) + 1);
    m->file_action = VAULT_CMD_NEWS;
    return 1;
}

void mmm_ui_file_page(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    switch (m->file_action) {
    case VAULT_CMD_SEARCH:
    case VAULT_CMD_NEWS:
        mmm_submit_file_page(s, cursor, m->file_filter);
        break;
    case VAULT_CMD_IN:
    case VAULT_CMD_CHILDREN:
        mmm_submit_file_page(s, cursor, NULL);
        break;
    case VAULT_CMD_TEXT: {
        OperationRequest *q = mmm_request(s, 'Y');
        if (q) {
            q->action = VAULT_CMD_TEXT;
            q->number = m->file_text_id;
            snprintf(q->title, sizeof(q->title), "%u", cursor);
            mmm_submit(s, q, JOB_FILES);
        }
        break;
    }
    default:
        mmm_simple_operation(s, 'Y', m->file_action, cursor, JOB_FILES);
        break;
    }
}

void mmm_ui_open_filer(Session *s, const char *path) {
    MmmUi *m = mmm_state(s);
    m->screen = FILER_SCREEN;
    m->service_next = 0;
    mmm_file_enter(s, *path ? path : m->file_path);
}

void mmm_file_enter(Session *s, const char *path) {
    MmmUi *m = mmm_state(s);
    const char *name = !strcmp(path, "-") ? "" : path;
    if (!mmm_filer_field_valid(name, MMM_FILE_PATH_MAX)) {
        mmm_bad_service_command(s);
        return;
    }
    if (submit_listing(s, VAULT_CMD_CHILDREN, 0, name, NULL)) {
        /* After unlock the source is requested_path itself. */
        memmove(m->requested_path, name, strlen(name) + 1);
        m->file_action = VAULT_CMD_CHILDREN;
    }
}

void mmm_file_parent(Session *s) {
    const MmmUi *m = mmm_view(s);
    char parent[sizeof(m->file_path)];
    strcpy(parent, m->file_path);
    vault_trim_board_path(parent);
    mmm_file_enter(s, parent);
}

static void filer_upload(Session *s, TransferMode mode, const char *argument) {
    const MmmUi *m = mmm_view(s);
    const char *path = vault_path(m->file_path);
    char text[sizeof(m->file_path) + 1 + MMM_FILE_UPLOAD_MAX];
    snprintf(text, sizeof(text), "%.*s%s%.*s", MMM_FILE_PATH_MAX, path, *argument ? "|" : "",
             MMM_FILE_UPLOAD_MAX, argument);
    mmm_ui_transfer(s, mode, 0, text);
}

static void filer_send_batch(Session *s) {
    char text[180];
    unsigned count;
    if (!batch_format_pending(&mmm_view(s)->files, text, sizeof(text), &count) || !count) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BATCH_EMPTY, NULL);
        return;
    }
    mmm_ui_transfer(s, VAULT_SEND_BATCH, 0, text);
}

int mmm_batch_prune(BatchSelection *files, const char *key, const char *argument) {
    if (!*key || key[1]) {
        return 0;
    }
    unsigned char command = command_ascii_upper((unsigned char)*key);
    if (command == 'C') {
        batch_reset(files);
        return 1;
    }
    uint32_t id;
    if (command != 'D' || !mmm_number(argument, &id)) {
        return 0;
    }
    batch_remove(files, id);
    return 1;
}

void mmm_ui_batch_choice(Session *s, int close_after) {
    MmmUi *m = mmm_state(s);
    filer_send_batch(s);
    m->close_after_batch = close_after && s->connection.zmodem_start;
}

int mmm_file_target(const MmmUi *m, const char *argument, uint32_t *id) {
    return mmm_number_or(argument, m->selected_file, id) && *id;
}

void mmm_ui_file_info(Session *s, uint32_t id, int add_to_batch) {
    mmm_simple_operation(s, 'Y', VAULT_CMD_INFO, id, add_to_batch ? JOB_FILE_ADD : JOB_FILES);
}

int mmm_ui_filer_command(Session *s, const char *name, const char *arg) {
    MmmUi *m = mmm_state(s);
    int single_file = transfer_single_file_only(s->connection.transfer_protocol);
    MmmFileInput input = mmm_filer_parse(name, arg, single_file);
    switch (input.action) {
    case MMM_FILE_CD:
        mmm_file_enter(s, arg);
        break;
    case MMM_FILE_LIST:
        m->file_action = VAULT_CMD_IN;
        mmm_ui_file_page(s, 0);
        break;
    case MMM_FILE_DIRS:
        mmm_file_enter(s, m->file_path);
        break;
    case MMM_FILE_MORE:
        if (!m->service_next) {
            return 0;
        }
        mmm_ui_file_page(s, m->service_next);
        break;
    case MMM_FILE_FIND:
        strcpy(m->file_filter, arg);
        m->file_action = VAULT_CMD_SEARCH;
        mmm_ui_file_page(s, 0);
        break;
    case MMM_FILE_TEXT:
        m->file_action = VAULT_CMD_TEXT;
        m->file_text_id = input.id;
        mmm_ui_file_page(s, 0);
        break;
    case MMM_FILE_INFO:
    case MMM_FILE_ADD:
        mmm_ui_file_info(s, input.id, input.action == MMM_FILE_ADD);
        break;
    case MMM_FILE_GET:
        mmm_ui_transfer(s, VAULT_DOWNLOAD, input.id, "");
        break;
    case MMM_FILE_UNLOCK:
        strcpy(m->requested_path, *arg ? arg : m->file_path);
        m->input = INPUT_FILE_PASSWORD;
        break;
    case MMM_FILE_PUT:
        filer_upload(s, VAULT_UPLOAD_IN, arg);
        break;
    case MMM_FILE_RESUME:
        filer_upload(s, VAULT_RESUME, arg);
        break;
    case MMM_FILE_PUT_BATCH:
        filer_upload(s, VAULT_UPLOAD_BATCH, arg);
        break;
    case MMM_FILE_BATCH:
        filer_send_batch(s);
        break;
    case MMM_FILE_CLEAR:
        batch_reset(&m->files);
        break;
    case MMM_FILE_UNMATCHED:
        return 0;
    }
    return 1;
}

void mmm_show_vault_files(Session *s, const VaultQueryFiles *files) {
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_vault_files(s, files, (DisplayListView){0}, 1, text, sizeof(text))) {
        session_impl_queue_text(s, text);
    } else {
        session_display_unavailable(s);
    }
}

/* Commit the requested path only when its children have arrived. */
static void file_directory_result(Session *s, const VaultQueryChildren *children) {
    MmmUi *m = mmm_state(s);
    strcpy(m->file_path, m->requested_path);
    m->service_next = children->next;
    const int numbered = ktbbs_active(s);
    if (numbered) {
        ktbbs_remember_file_children(s, children);
    }
    DisplayListView view = {.path = *m->file_path ? m->file_path : "/"};
    if (!session_display_emit_vault_children(s, children, view, numbered)) {
        session_display_unavailable(s);
    }
    if (big_model_active(s)) {
        big_model_menu(s, 0);
    } else if (s->ui_binding.active == session_ui_mmm() ||
               s->ui_binding.active == session_ui_mash() || erika_active(s)) {
        mmm_menu(s, 1);
    }
}

static void show_file_board(Session *s, const VaultBoard *board, int extended) {
    DisplayMenuView view = {.vault_board = board, .vault_board_extended = extended};
    session_display_menu_or_notice(s, DISPLAY_GUIDE_FILE_BOARD_SETTINGS, &view);
    if (!view.vault_board_extended) {
        return;
    }
    size_t length = strlen(board->info);
    if (length) {
        session_impl_queue_text(s, board->info);
        if (board->info[length - 1] != '\n') {
            session_impl_queue_text(s, "\r\n");
        }
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_FILE_BOARD_OPTIONS, &view);
}

static void file_detail_result(Session *s, const VaultQueryDetail *file, int add) {
    if (add) {
        MmmUi *m = mmm_state(s);
        int selected =
            batch_add_sized(&m->files, file->entry.id, ln_batch_file_limit(), file->entry.size);
        session_display_menu_or_notice(
            s, selected ? DISPLAY_GUIDE_FILE_SELECTED : DISPLAY_GUIDE_FILE_QUEUE_FULL, NULL);
        return;
    }
    char detail[DISPLAY_OUTPUT_MAX];
    if (session_display_vault_detail(s, file, 1, detail, sizeof(detail))) {
        session_impl_queue_text(s, detail);
    } else {
        session_display_unavailable(s);
    }
}

static void file_feedback(Session *s, const OperationFeedback *feedback) {
    if (feedback->page_found) {
        mmm_state(s)->service_next = feedback->page_next;
    }
    if (feedback->changed_file_action != VAULT_CMD_DELETE || !feedback->changed_file_id) {
        session_display_unavailable(s);
        return;
    }
    const DisplayListRow row = {.id = feedback->changed_file_id};
    session_display_menu_or_notice(s, DISPLAY_GUIDE_FILE_REMOVED, &(DisplayMenuView){.row = &row});
}

static void file_text_result(Session *s, const OperationFileText *file) {
    if (file->size > sizeof(file->text)) {
        return;
    }
    MmmUi *m = mmm_state(s);
    char text[sizeof(file->text) + 1];
    memcpy(text, file->text, file->size);
    text[file->size] = 0;
    session_impl_queue_text(s, text);
    session_impl_queue_text(s, "\r\n");
    m->service_next = file->next;
}

void mmm_file_result(Session *s, const OperationResult *r, const OperationPage *page, int add) {
    if (!page) {
        file_feedback(s, &r->feedback);
        return;
    }
    switch (page->kind) {
    case OPERATION_PAGE_FILE_BOARD_INFO:
        show_file_board(s, &page->data.file_board_info.board, page->data.file_board_info.extended);
        break;
    case OPERATION_PAGE_FILE_TEXT:
        file_text_result(s, &page->data.file_text);
        break;
    case OPERATION_PAGE_FILES:
        mmm_state(s)->service_next = page->data.files.next;
        mmm_show_vault_files(s, &page->data.files);
        break;
    case OPERATION_PAGE_FILE_CHILDREN:
        file_directory_result(s, &page->data.file_children);
        break;
    case OPERATION_PAGE_FILE_DETAIL:
        file_detail_result(s, &page->data.file_detail, add);
        break;
    default:
        session_display_unavailable(s);
        break;
    }
}
