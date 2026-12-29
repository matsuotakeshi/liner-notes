#include "session_wwiv.h"
#include "session_display.h"
#include "mmm_input.h"
#include "vault_commands.h"
#include "session_transfer_keys.h"
#include "session_vault_request.h"

void wwiv_pds_menu(Session *s) {
    if (wwiv_view(s)->pds_batch) {
        session_display_menu_or_notice(s, DISPLAY_FILE_BATCH_MENU, NULL);
    } else {
        session_display_menu_or_notice(s, DISPLAY_FILES_MENU, NULL);
        mmm_extensions_hint(s);
    }
}

static void list_dirs(Session *s, uint32_t cursor, uint32_t base) {
    WwivUi *u = wwiv_state(s);
    if (mmm_simple_operation(s, 'Y', VAULT_CMD_BOARDS, cursor, JOB_FILES)) {
        u->dir_base = base;
        u->dir_count = 0;
        u->dir_next = 0;
        u->file_next_is_dirs = 1;
    }
}

static void enter_dir(Session *s, uint32_t number) {
    WwivUi *u = wwiv_state(s);
    if (number <= u->dir_base || number - u->dir_base > u->dir_count) {
        mmm_bad_service_command(s);
        return;
    }
    unsigned row = number - u->dir_base - 1;
    mmm_file_enter(s, u->dirs[row]);
    if (s->core.pending) {
        u->dir_pending = number;
        strcpy(u->pending_label, u->labels[row]);
    }
}

/** Keep the directory page available for selection when resetting file pagination. */
static void reset_file_listing(WwivUi *u) {
    u->file_next = 0;
    u->file_next_is_dirs = 0;
}

static void files_page(Session *s, uint32_t cursor) {
    WwivUi *u = wwiv_state(s);
    const MmmUi *m = &u->common;
    char window[SESSION_VAULT_WINDOW_BYTES];
    const char *filter = NULL;
    if (m->file_action == VAULT_CMD_NEWS) {
        session_vault_news_window(window, u->file_since, UINT64_MAX);
        filter = window;
    } else if (m->file_action == VAULT_CMD_SEARCH_NAME ||
               m->file_action == VAULT_CMD_SEARCH_DESCRIPTION) {
        filter = m->file_filter;
    }
    if (mmm_submit_file_page(s, cursor, filter)) {
        reset_file_listing(u);
    }
}

static void protocol_menu(Session *s, int upload) {
    WwivUi *u = wwiv_state(s);
    if (!session_helper_transfer_available(s)) {
        mmm_bad_service_command(s);
        return;
    }
    u->file_upload = upload;
    u->question = WWIV_PROTOCOL;
    session_display_menu_or_notice(s, DISPLAY_PROTOCOL_CHOICES, NULL);
    if (upload) {
        session_display_menu_or_notice(s, DISPLAY_XMODEM_UPLOAD_HINT, NULL);
    }
}

/** Build name|bytes|description without changing the original spelling of the
 * byte count. The destination is separate and remains untouched on rejection. */
static int xmodem_upload(char *out, size_t capacity, const char *argument,
                         const char *description) {
    const char *split = strchr(argument, '|');
    uint32_t bytes;
    if (!split || split == argument || !mmm_number(split + 1, &bytes)) {
        return 0;
    }
    size_t length = strlen(argument);
    size_t desc = strlen(description);
    if (length >= capacity || desc + 1 >= capacity - length) {
        return 0;
    }
    memcpy(out, argument, length);
    out[length] = '|';
    memcpy(out + length + 1, description, desc + 1);
    return 1;
}

static void protocol_answer(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    if (wwiv_key(c, "Q")) {
        return;
    }
    unsigned protocol;
    if (!*c.key || c.key[1] || !session_transfer_key(TRANSFER_KEYS_WWIV, c.key[0], &protocol) ||
        (*c.argument && (!u->file_upload || protocol != PROTOCOL_XMODEM))) {
        mmm_bad_service_command(s);
        return;
    }
    /* A malformed XMODEM argument leaves the chosen protocol in effect. */
    mmm_ui_select_protocol(s, protocol);
    if (!u->file_upload) {
        mmm_ui_transfer(s, VAULT_DOWNLOAD, u->target_id, "");
        return;
    }

    char combined[sizeof(u->upload_text)];
    const char *upload = u->upload_text;
    if (protocol == PROTOCOL_XMODEM) {
        if (!xmodem_upload(combined, sizeof(combined), c.argument, u->upload_text)) {
            mmm_bad_service_command(s);
            return;
        }
        upload = combined;
    }
    if (!mmm_ui_filer_command(s, "put", upload)) {
        mmm_bad_service_command(s);
    }
}

static void file_detail(Session *s, uint32_t id, int download) {
    WwivUi *u = wwiv_state(s);
    if (download) {
        u->target_id = id;
    }
    mmm_ui_file_info(s, id, 0);
    if (download && s->core.pending) {
        u->question = WWIV_PROTOCOL;
    }
}

/* Inline D/P arguments and prompted answers use the same submission rules.
 * Only the caller can distinguish an omitted argument from an empty answer. */
static void download_id(Session *s, const char *text) {
    uint32_t id;
    if (mmm_number(text, &id)) {
        file_detail(s, id, 1);
    } else {
        mmm_bad_service_command(s);
    }
}

static void file_date(Session *s, const char *text) {
    if (strlen(text) == sizeof("YYYY-MM-DD") - 1) {
        wwiv_setting(s, WWIV_FILE_DATE_SET, text, 0);
    } else {
        mmm_bad_service_command(s);
    }
}

static void batch_list(Session *s) {
    DisplayTransferView summary;
    mmm_batch_rows(s, DISPLAY_WWIV_BATCH_ROW, 0, &summary);
    session_display_menu_or_notice(s, DISPLAY_WWIV_BATCH_TOTAL,
                                   &(DisplayMenuView){.transfer = &summary});
}

static void batch_command(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    BatchSelection *b = &u->common.files;
    uint32_t id;
    if (wwiv_key(c, "Q")) {
        u->pds_batch = 0;
        wwiv_pds_menu(s);
    } else if (wwiv_key(c, "A") && mmm_number(c.argument, &id)) {
        mmm_ui_file_info(s, id, 1);
    } else if (mmm_batch_prune(b, c.key, c.argument)) {
        return;
    } else if (wwiv_key(c, "L") || wwiv_key(c, "")) {
        batch_list(s);
    } else if (wwiv_key(c, "?")) {
        wwiv_pds_menu(s);
    } else if (wwiv_key(c, "PROTOCOL") && session_helper_transfer_available(s) &&
               mmm_ui_transfer_protocol(s, c.argument)) {
        return;
    } else if ((wwiv_key(c, "Y") || wwiv_key(c, "O")) && !*c.argument &&
               session_helper_transfer_available(s)) {
        mmm_ui_batch_choice(s, wwiv_key(c, "O"));
    } else {
        mmm_bad_service_command(s);
    }
}

int wwiv_pds_question(Session *s, WwivCommand c, char *raw) {
    WwivUi *u = wwiv_state(s);
    WwivQuestion question = u->question;
    if (u->common.screen != FILER_SCREEN) {
        return 0;
    }
    u->question = WWIV_NO_QUESTION;
    if (question == WWIV_PROTOCOL) {
        protocol_answer(s, c);
    } else if (question == WWIV_FILE_ID) {
        if (!wwiv_key(c, "Q")) {
            download_id(s, raw);
        }
    } else if (question == WWIV_FILE_DATE) {
        if (!wwiv_key(c, "Q")) {
            file_date(s, raw);
        }
    } else if (question == WWIV_FILE_DELETE) {
        if (wwiv_key(c, "Y") && !*c.argument) {
            mmm_simple_operation(s, 'Y', VAULT_CMD_DELETE, u->file_delete, JOB_FILES);
        }
    } else {
        return 0;
    }
    return 1;
}

static void continue_listing(Session *s) {
    const WwivUi *u = wwiv_view(s);
    uint32_t next = u->file_next_is_dirs ? u->dir_next : u->file_next;
    if (!next) {
        mmm_bad_service_command(s);
    } else if (u->file_next_is_dirs) {
        list_dirs(s, next, u->dir_base + u->dir_count);
    } else {
        files_page(s, next);
    }
}

static int listing_command(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    uint32_t number;
    if (wwiv_key(c, "*")) {
        list_dirs(s, 0, 0);
    } else if (wwiv_key(c, "MORE")) {
        continue_listing(s);
    } else if (!*c.argument && mmm_number(c.key, &number)) {
        enter_dir(s, number);
    } else if (wwiv_key(c, "L")) {
        m->file_action = VAULT_CMD_IN;
        files_page(s, 0);
    } else if ((wwiv_key(c, "S") || wwiv_key(c, "F")) && *c.argument &&
               mmm_filer_field_valid(c.argument, MMM_FILE_FILTER_MAX)) {
        strcpy(m->file_filter, c.argument);
        m->file_action = wwiv_key(c, "S") ? VAULT_CMD_SEARCH_NAME : VAULT_CMD_SEARCH_DESCRIPTION;
        files_page(s, 0);
    } else if (wwiv_key(c, "N") && !*c.argument) {
        wwiv_setting(s, WWIV_FILE_DATE_GET, NULL, 0);
    } else if (wwiv_key(c, "P")) {
        if (!*c.argument) {
            u->question = WWIV_FILE_DATE;
        } else {
            file_date(s, c.argument);
        }
    } else {
        return 0;
    }
    return 1;
}

/* Opening the batch list does not require a transfer helper. The batch
 * handler checks availability when a protocol or transfer is requested. */
static int transfer_command(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    if (wwiv_key(c, "D") && session_helper_transfer_available(s)) {
        if (!*c.argument) {
            u->question = WWIV_FILE_ID;
        } else {
            download_id(s, c.argument);
        }
    } else if (wwiv_key(c, "U") && session_helper_transfer_available(s) &&
               mmm_filer_field_valid(c.argument, MMM_FILE_UPLOAD_MAX)) {
        strcpy(u->upload_text, c.argument);
        protocol_menu(s, 1);
    } else if (wwiv_key(c, "X") && !*c.argument) {
        u->pds_batch = 1;
        wwiv_pds_menu(s);
        batch_list(s);
    } else if (wwiv_key(c, "RESUME") && session_helper_transfer_available(s)) {
        return mmm_ui_filer_command(s, "resume", c.argument);
    } else {
        return 0;
    }
    return 1;
}

void wwiv_pds_line(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    uint32_t id;
    if (u->pds_batch) {
        batch_command(s, c);
        return;
    }
    if (wwiv_key(c, "?")) {
        wwiv_pds_menu(s);
    } else if (wwiv_key(c, "Q")) {
        wwiv_home(s);
    } else if (listing_command(s, c)) {
        return;
    } else if (wwiv_key(c, "B") && mmm_number(c.argument, &id)) {
        file_detail(s, id, 0);
    } else if (transfer_command(s, c)) {
        return;
    } else if (wwiv_key(c, "UNLOCK") && !*c.argument &&
               mmm_ui_filer_command(s, "unlock", c.argument)) {
        return;
    } else if (wwiv_key(c, "R") && mmm_number(c.argument, &id)) {
        u->file_delete = id;
        u->question = WWIV_FILE_DELETE;
    } else {
        mmm_bad_service_command(s);
    }
}

static void show_directories(Session *s, const VaultQueryBoards *boards) {
    WwivUi *u = wwiv_state(s);
    u->dir_count = (unsigned)boards->count;
    u->dir_next = boards->next;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < u->dir_count; i++) {
        const VaultBoard *b = &boards->rows[i];
        strcpy(u->dirs[i], b->name);
        strcpy(u->labels[i], *b->display ? b->display : *b->name ? b->name : "/");
        rows[i] = (DisplayListRow){.number = u->dir_base + i + 1,
                                   .title = *b->name ? b->name : "/",
                                   .description = u->labels[i]};
    }
    if (!session_display_emit_list(s, DISPLAY_DIRECTORY_ROWS,
                                   (DisplayListView){.next = boards->next}, rows, boards->count)) {
        session_display_unavailable(s);
    }
}

static void date_result(Session *s, const OperationResult *r) {
    WwivUi *u = wwiv_state(s);
    u->file_since = r->since;
    if (r->service_action == WWIV_FILE_DATE_GET) {
        u->common.file_action = VAULT_CMD_NEWS;
        files_page(s, 0);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_DATE_SAVED, NULL);
    }
}

static void directory_entered(Session *s) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    strcpy(m->file_path, m->requested_path);
    u->dir_selected = u->dir_pending;
    strcpy(u->dir_label, u->pending_label);
    reset_file_listing(u);
    wwiv_pds_menu(s);
}

void wwiv_pds_result(Session *s, MmmJob job, const OperationResult *r, SessionResultView result) {
    WwivUi *u = wwiv_state(s);
    const OperationPage *p = result.page;
    if (job == JOB_WWIV_SETTING) {
        date_result(s, r);
    } else if (p && p->kind == OPERATION_PAGE_FILE_BOARDS) {
        show_directories(s, &p->data.file_boards);
    } else if (p && p->kind == OPERATION_PAGE_FILES) {
        u->file_next = p->data.files.next;
        mmm_show_vault_files(s, &p->data.files);
    } else if (p && p->kind == OPERATION_PAGE_FILE_CHILDREN) {
        directory_entered(s);
    } else {
        int detail = p && p->kind == OPERATION_PAGE_FILE_DETAIL;
        mmm_file_result(s, r, p, detail && job == JOB_FILE_ADD);
        if (detail && job != JOB_FILE_ADD && u->question == WWIV_PROTOCOL) {
            protocol_menu(s, 0);
        }
    }
}
