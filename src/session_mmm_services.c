#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "session_display.h"
#include "terminal_limits.h"
#include "session_big_model.h"
#include "session_wani_bbs.h"
#include "session_vs.h"
#include "session_wwiv.h"
#include "session_erika_k.h"
#include "mmm_input.h"
#include "vault_commands.h"
#include "member_fields.h"
#include "chat.h"
#include "batch_protocol.h"
#include "preference_protocol.h"
#include "runtime_limits.h"
#include "zmodem_host.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>

PasswordAction mmm_password_step(Session *s, MmmPasswordChange *change, const char *line,
                                 MmmPasswordStep step) {
    size_t length = strlen(line);
    PasswordAction action =
        password_flow_action(step.mode, 1, step.cancel, length, !strcmp(line, change->old_password),
                             !strcmp(line, change->new_password));
    if (action == PASSWORD_STORE_OLD) {
        memcpy(change->old_password, line, length + 1);
    } else if (action == PASSWORD_STORE_NEW) {
        memcpy(change->new_password, line, length + 1);
    } else if (action == PASSWORD_CHANGE) {
        OperationRequest *q = mmm_request(s, 'k');
        if (q) {
            strcpy(q->password, change->old_password);
            strcpy(q->new_password, change->new_password);
            mmm_submit(s, q, step.job);
        }
    } else if (action != PASSWORD_CANCEL) {
        session_display_menu_or_notice(s, step.failure, NULL);
    }
    return action;
}

void mmm_bad_service_command(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_DIALOG_INVALID_ARGUMENT, NULL);
}

void mmm_simple_operation(Session *s, char op, int action, uint32_t number, MmmJob job) {
    OperationRequest *q = mmm_request(s, op);
    if (q) {
        q->action = action;
        q->number = number;
        mmm_submit(s, q, job);
    }
}

void mmm_mail_list(Session *s, MailListMode mode, uint32_t cursor) {
    OperationRequest *q = mmm_request(s, 'm');
    if (q) {
        q->action = 'L';
        q->number = (uint32_t)mode;
        q->cursor = cursor;
        if (mode == MAIL_LIST_SEARCH || mode == MAIL_LIST_NEWS)
            strcpy(q->title, mmm_view(s)->mail_filter);
        if (mmm_submit(s, q, JOB_MAIL))
            mmm_state(s)->mail_mode = mode;
    }
}

int mmm_ui_select_protocol(Session *s, unsigned protocol) {
    const DisplayTransferView selection = {.protocol =
                                               transfer_protocol_name(protocol, TRANSFER_LOWER)};
    if (!selection.protocol) {
        return 0;
    }
    s->connection.transfer_protocol = protocol;
    session_display_menu_or_notice(s, DISPLAY_MMM_PROTOCOL_SELECTED,
                                   &(DisplayMenuView){.transfer = &selection});
    return 1;
}

int mmm_ui_transfer_protocol(Session *s, const char *name) {
    unsigned selected = s->connection.transfer_protocol;
    if (*name && !transfer_protocol_parse(name, TRANSFER_LOWER, &selected)) {
        return 0;
    }
    return mmm_ui_select_protocol(s, selected);
}

void mmm_ui_transfer(Session *s, TransferMode mode, uint32_t id, const char *text) {
    unsigned protocol = s->connection.transfer_protocol;
    switch (transfer_check_selection(mode, protocol)) {
    case TRANSFER_NEEDS_ZMODEM:
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_RESUME_PROTOCOL, NULL)) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_RESUME_PROTOCOL, NULL);
        }
        return;
    case TRANSFER_NEEDS_BATCH:
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_SINGLE_ONLY, NULL)) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_SINGLE_FILE_PROTOCOL, NULL);
        }
        return;
    case TRANSFER_SELECTION_OK:
        break;
    }
    if (!session_helper_transfer_available(s)) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_UNAVAILABLE, NULL))
            session_display_unavailable(s);
        return;
    }
    OperationRequest *q = mmm_request(s, '@');
    if (!q)
        return;
    q->action = session_transfer_action(mode);
    if (!mmm_submit(s, q, JOB_TRANSFER))
        return;
    s->connection.zmodem_protocol = protocol;
    s->connection.zmodem_receive = mode;
    s->connection.zmodem_id = id;
    snprintf(s->connection.zmodem_text, sizeof(s->connection.zmodem_text), "%s", text);
    s->connection.zmodem_start = 1;
}

void mmm_pfile_receive(Session *s, const char *bytes) {
    PersonalTextMode mode = transfer_personal_text_mode(s->connection.transfer_protocol);
    if (mode == PERSONAL_TEXT_EXACT_SIZE) {
        unsigned length = 0;
        for (const char *p = bytes; *p; p++) {
            if (*p < '0' || *p > '9' || length > MMM_PFILE_MAX) {
                mmm_bad_service_command(s);
                return;
            }
            length = 10 * length + (unsigned)(*p - '0');
        }
        if (!*bytes || length > MMM_PFILE_MAX) {
            if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_PERSONAL_SIZE, NULL))
                session_display_menu_or_notice(s, DISPLAY_DIALOG_PERSONAL_XMODEM_SIZE, NULL);
            return;
        }
        char count[16];
        snprintf(count, sizeof(count), "%u", length);
        mmm_ui_transfer(s, ZHOST_RECEIVE_PERSONAL, 0, count);
        return;
    }
    if (mode == PERSONAL_TEXT_UNSUPPORTED) {
        if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_PERSONAL_PROTOCOL, NULL))
            session_display_menu_or_notice(s, DISPLAY_DIALOG_PERSONAL_PROTOCOL, NULL);
        return;
    }
    if (*bytes) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_ui_transfer(s, ZHOST_RECEIVE_PERSONAL, 0, "");
}

static int numbered_mail(Session *s, MmmMailNumber input) {
    switch (input.action) {
    case MMM_MAIL_UNMATCHED:
        return 0;
    case MMM_MAIL_INVALID:
        mmm_bad_service_command(s);
        break;
    case MMM_MAIL_FILES: {
        OperationRequest *q = mmm_request(s, 'm');
        if (q) {
            q->action = 'I';
            q->cursor = input.number;
            mmm_submit(s, q, JOB_MAIL);
        }
        break;
    }
    case MMM_MAIL_REPLY:
        mmm_simple_operation(s, 'm', 'Q', input.number, JOB_MAIL);
        break;
    case MMM_MAIL_READ:
    case MMM_MAIL_SAVE:
        mmm_simple_operation(s, 'm', 'R', input.number,
                             input.action == MMM_MAIL_SAVE ? JOB_PFILE_MAIL : JOB_MAIL);
        break;
    case MMM_MAIL_GET:
        mmm_ui_transfer(s, MAIL_DOWNLOAD, input.number, "");
        break;
    case MMM_MAIL_GET_ALL:
        mmm_simple_operation(s, '}', 'B', input.number, JOB_MAIL_BATCH);
        break;
    case MMM_MAIL_DELETE:
    case MMM_MAIL_KILL:
        mmm_simple_operation(s, 'm', input.action == MMM_MAIL_KILL ? 'K' : 'D', input.number,
                             JOB_MAIL);
        break;
    }
    return 1;
}

int mmm_ui_mail_command(Session *s, const char *name, char *arg) {
    MmmUi *m = mmm_state(s);
    if (!*name || !strcmp(name, "inbox")) {
        mmm_mail_list(s, MAIL_LIST_INBOX, 0);
    } else if (!strcmp(name, "sent")) {
        mmm_mail_list(s, MAIL_LIST_SENT, 0);
    } else if (!strcmp(name, "unread")) {
        mmm_mail_list(s, MAIL_LIST_UNREAD, 0);
    } else if (!strcmp(name, "more") && m->service_next) {
        mmm_mail_list(s, m->mail_mode, m->service_next);
    } else if (!strcmp(name, "find") && *arg && mmm_ui_text_valid(arg, 80)) {
        strcpy(m->mail_filter, arg);
        mmm_mail_list(s, MAIL_LIST_SEARCH, 0);
    } else if (!strcmp(name, "news")) {
        uint64_t since;
        if (!date_filter(arg, &since)) {
            return 0;
        }
        strcpy(m->mail_filter, arg);
        mmm_mail_list(s, MAIL_LIST_NEWS, 0);
    } else if (!strcmp(name, "notify")) {
        unsigned mode = 0;
        if (!strcmp(arg, "on")) {
            mode = 1;
        } else if (!strcmp(arg, "off")) {
            mode = 2;
        } else if (*arg) {
            return 0;
        }
        mmm_simple_operation(s, 'm', 'U', mode, JOB_MAIL);
    } else if (!strcmp(name, "resume")) {
        mmm_simple_operation(s, 'm', 'O', 0, JOB_MAIL);
    } else if (!strcmp(name, "next")) {
        mmm_simple_operation(s, 'm', 'N', 0, JOB_MAIL);
    } else if (!strcmp(name, "send") && *arg && mmm_ui_text_valid(arg, 32)) {
        OperationRequest *q = mmm_request(s, 'm');
        if (q) {
            q->action = 'B';
            strcpy(q->username, arg);
            mmm_submit(s, q, JOB_MAIL);
        }
    } else if (!strcmp(name, "upload") && mmm_ui_text_valid(arg, 240)) {
        mmm_ui_transfer(s, MAIL_UPLOAD, 0, arg);
    } else if ((!strcmp(name, "uploadbatch") || !strcmp(name, "resumebatch")) &&
               mmm_ui_text_valid(arg, 80)) {
        mmm_ui_transfer(s, name[0] == 'r' ? MAIL_RESUME_BATCH : MAIL_UPLOAD_BATCH, 0, arg);
    } else {
        return numbered_mail(s, mmm_mail_number(name, arg));
    }
    return 1;
}

void mmm_ui_file_page(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, 'Y');
    if (!q)
        return;
    const char *path = *m->file_path ? m->file_path : "-";
    q->action = m->file_action;
    q->number = cursor;
    if (q->action == VAULT_CMD_SEARCH || q->action == VAULT_CMD_NEWS)
        snprintf(q->body, sizeof(q->body), "%s|%s", path, m->file_filter);
    else if (q->action == VAULT_CMD_IN || q->action == VAULT_CMD_CHILDREN)
        strcpy(q->title, path);
    else if (q->action == VAULT_CMD_TEXT) {
        q->number = m->file_text_id;
        snprintf(q->title, sizeof(q->title), "%u", cursor);
    }
    mmm_submit(s, q, JOB_FILES);
}

void mmm_file_enter(Session *s, const char *path) {
    MmmUi *m = mmm_state(s);
    const char *name = !strcmp(path, "-") ? "" : path;
    if (!mmm_ui_text_valid(name, MMM_FILE_PATH_MAX) || strchr(name, '|')) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Y');
    if (q) {
        q->action = VAULT_CMD_CHILDREN;
        strcpy(q->title, *name ? name : "-");
        if (mmm_submit(s, q, JOB_FILES)) {
            strcpy(m->requested_path, name);
            m->file_action = VAULT_CMD_CHILDREN;
        }
    }
}

static void filer_upload(Session *s, TransferMode mode, const char *argument) {
    const MmmUi *m = mmm_view(s);
    const char *path = *m->file_path ? m->file_path : "-";
    char text[sizeof(m->file_path) + 1 + MMM_FILE_UPLOAD_MAX];
    snprintf(text, sizeof(text), "%.*s%s%.*s", MMM_FILE_PATH_MAX, path, *argument ? "|" : "",
             MMM_FILE_UPLOAD_MAX, argument);
    mmm_ui_transfer(s, mode, 0, text);
}

static void filer_send_batch(Session *s) {
    char text[180];
    BatchIds ids = batch_ids(&mmm_view(s)->files, 1);
    if (!ids.count || !batch_format_ids(&ids, text, sizeof(text))) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BATCH_EMPTY, NULL);
        return;
    }
    mmm_ui_transfer(s, VAULT_SEND_BATCH, 0, text);
}

int mmm_ui_filer_command(Session *s, const char *name, char *arg) {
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
        mmm_simple_operation(s, 'Y', VAULT_CMD_INFO, input.id,
                             input.action == MMM_FILE_ADD ? JOB_FILE_ADD : JOB_FILES);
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

void mmm_profile(Session *s, const char *arg) {
    if (!mmm_ui_text_valid(arg, 32)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = 7;
        strcpy(q->username, arg);
        mmm_submit(s, q, JOB_PROFILE);
    }
}

void mmm_ui_profile_search(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = 10;
        q->scope = m->profile_scope;
        q->number = m->profile_group;
        q->cursor = cursor;
        strcpy(q->title, m->profile_filter);
        mmm_submit(s, q, JOB_PROFILE);
    }
}

static void save_preferences(Session *s) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, BOARD_PREFERENCES);
    if (q) {
        const PreferenceRecord record = {.language = m->language == LANGUAGE_EN,
                                         .pager = m->pager,
                                         .editor = m->editor,
                                         .columns = s->connection.columns,
                                         .rows = s->connection.rows,
                                         .aux = m->ui_aux};
        q->number = BOARD_PREF_SAVE;
        preference_encode_fields(q, &record);
        mmm_submit(s, q, JOB_PREF);
    }
}

static int profile_field_command(Session *s, const char *name, char *arg) {
    MmmUi *m = mmm_state(s);
    char *value = mmm_split_verb(arg);
    for (char *p = arg; *p; p++) {
        if (*p >= 'a' && *p <= 'z') {
            *p = (char)(*p - 'a' + 'A');
        }
    }
    int field = profile_field(arg);
    if (field < 0 || !mmm_ui_text_valid(value, 320)) {
        return 0;
    }
    if (!strcmp(name, "findfield")) {
        if (!*value || strlen(value) > 80) {
            return 0;
        }
        m->profile_scope = (unsigned)field + 1;
        strcpy(m->profile_filter, value);
        mmm_ui_profile_search(s, 0);
        return 1;
    }
    int privacy = !strcmp(name, "privacy");
    uint32_t visibility = 0;
    if (privacy && !profile_visibility_parse(value, PROFILE_LOWER, &visibility)) {
        return 0;
    }
    OperationRequest *q = mmm_request(s, ')');
    if (q) {
        q->number = (uint32_t)field;
        if (privacy) {
            q->action = 'V';
            q->cursor = visibility;
        } else {
            strcpy(q->body, value);
        }
        mmm_submit(s, q, JOB_PROFILE);
    }
    return 1;
}

int mmm_ui_term_command(Session *s, char *name, char *arg) {
    MmmUi *m = mmm_state(s);
    if (!strcmp(name, "lang")) {
        if (session_display_language_list(s, arg) ||
            session_display_language_save(s, arg, m->language)) {
            return 1;
        }
        if (!session_display_choose_language(s, arg, &m->language)) {
            session_display_menu_or_notice(s, DISPLAY_LANGUAGE_ERROR, NULL);
            return 1;
        }
        session_display_menu_or_notice(s, DISPLAY_LANGUAGE_CHANGED, NULL);
    } else if (!strcmp(name, "size")) {
        uint32_t cols;
        uint32_t rows;
        const char *height = mmm_number_tail(arg, MMM_FIELD_NUMBER, &cols);
        if (!height || !mmm_number(height, &rows) || !terminal_size_valid(cols, rows)) {
            return 0;
        }
        session_dimensions(s, cols, rows);
    } else if (!strcmp(name, "load")) {
        mmm_simple_operation(s, BOARD_PREFERENCES, 0, BOARD_PREF_LOAD, JOB_PREF);
    } else if (!strcmp(name, "save")) {
        save_preferences(s);
    } else if (!strcmp(name, "profile")) {
        mmm_profile(s, arg);
    } else if (!strcmp(name, "more") && !*arg && m->profile_next) {
        mmm_ui_profile_search(s, m->profile_next);
    } else if (!strcmp(name, "find") && *arg && mmm_ui_text_valid(arg, 80)) {
        strcpy(m->profile_filter, arg);
        m->profile_scope = 0;
        mmm_ui_profile_search(s, 0);
    } else if (!strcmp(name, "ingroup")) {
        uint32_t group;
        if (!mmm_number(arg, &group)) {
            return 0;
        }
        m->profile_scope = 100;
        m->profile_group = group;
        m->profile_filter[0] = 0;
        mmm_ui_profile_search(s, 0);
    } else if (!strcmp(name, "set") || !strcmp(name, "privacy") || !strcmp(name, "findfield")) {
        return profile_field_command(s, name, arg);
    } else {
        return 0;
    }
    return 1;
}

void mmm_filter_peers(ChatPresence *list, unsigned long self) {
    unsigned kept = 0;
    for (unsigned i = 0; i < list->count; i++) {
        const ChatPresenceRow *peer = &list->rows[i];
        if (*peer->login && peer->connection != self) {
            list->rows[kept++] = *peer;
        }
    }
    list->count = kept;
}

const ChatPresenceRow *mmm_displayed_peer(const ChatPresence *list, unsigned long id,
                                          int telegram) {
    for (unsigned i = 0; i < list->count; i++) {
        const ChatPresenceRow *peer = &list->rows[i];
        if (peer->connection == id && (!telegram || peer->accepts_telegram)) {
            return peer;
        }
    }
    return NULL;
}

int mmm_collect_peers(const Session *s, ChatPresence *list) {
    if (!chat_presence(s->core.id, s->core.user, 0, list)) {
        return 0;
    }
    mmm_filter_peers(list, s->core.id);
    return 1;
}

void mmm_list_peers(Session *s, ChatPresence *list) {
    if (!mmm_collect_peers(s, list)) {
        return;
    }
    if (!session_display_emit_peers(s, list->rows, list->count, NULL)) {
        session_display_unavailable(s);
    }
}

void mmm_submit_chat_preference(Session *s, OperationRequest *request, ChatPreferenceAction setting,
                                const ChatPresenceRow *peer) {
    if (!request) {
        return;
    }
    request->action = 'p';
    request->number = setting;
    if (peer) {
        strcpy(request->body, peer->login);
    }
    mmm_submit(s, request, JOB_CHAT);
}

void mmm_set_telegram_reception(Session *s, int enabled) {
    OperationRequest *request = mmm_request(s, '&');
    ChatPreferenceAction setting = enabled ? CHAT_PREF_RECEIVE_ON : CHAT_PREF_RECEIVE_OFF;
    mmm_submit_chat_preference(s, request, setting, NULL);
}

static void submit_chat(Session *s, int action, unsigned long target, uint64_t generation,
                        const char *text) {
    OperationRequest *q = mmm_request(s, '&');
    if (!q)
        return;
    q->action = action;
    q->chat_target = target;
    q->chat_generation = generation;
    strcpy(q->body, text);
    mmm_submit(s, q, JOB_CHAT);
}

MmmTelegramTarget mmm_telegram_select(const Session *s, unsigned long connection) {
    return (MmmTelegramTarget){connection, chat_target_generation(s->core.id, connection)};
}

void mmm_telegram_send(Session *s, MmmTelegramTarget target, const char *text) {
    submit_chat(s, 'D', target.connection, target.generation, text);
}

void mmm_chat_request(Session *s, int action, unsigned long target, const char *text) {
    if (action == 'D') {
        mmm_telegram_send(s, mmm_telegram_select(s, target), text);
        return;
    }
    submit_chat(s, action, target, 0, text);
}

static void chat_line(Session *s, char *text) {
    if (!strcmp(text, "/leave") || !strcmp(text, ".") || !strcmp(text, "/")) {
        mmm_state(s)->chatting = 0;
        mmm_state(s)->screen = MAIN_SCREEN;
        chat_leave(s->core.id);
        mmm_menu(s, 1);
        return;
    }
    if (!strcmp(text, "?")) {
        mmm_menu(s, 1);
        return;
    }
    if (!strcmp(text, "/who")) {
        mmm_chat_request(s, 'O', 0, "");
        return;
    }
    if (!strncmp(text, "/wire ", 6)) {
        uint32_t id;
        const char *body = mmm_number_tail(text + 6, MMM_FIELD_NUMBER, &id);
        if (body && chat_text_valid(body)) {
            mmm_chat_request(s, 'D', id, body);
        } else {
            mmm_bad_service_command(s);
        }
    } else if (chat_text_valid(text) && (*text != '/' || !strncmp(text, "/say ", 5)))
        mmm_chat_request(s, 'S', 0, *text == '/' ? text + 5 : text);
    else
        mmm_bad_service_command(s);
}

void mmm_games(Session *s, uint32_t id) {
    mmm_state(s)->screen = GAMES_SCREEN;
    mmm_simple_operation(s, '}', 'J', id, JOB_GAME);
}

static void news_page(Session *s, uint32_t cursor, uint32_t board, int skip, MmmJob job) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'S';
        q->number = board;
        q->scope = skip;
        q->cursor = cursor;
        q->since = m->new_since;
        q->until = m->new_until;
        q->notes_unread = m->stream_is_board && !m->stream_all && job == JOB_NEW_PAGE;
        mmm_submit(s, q, job);
    }
}

void mmm_next_scan_board(Session *s) {
    MmmUi *m = mmm_state(s);
    m->scan_at++;
    m->scan_had_match = m->scan_index = 0;
}

void mmm_new_page(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    if (m->stream_is_board) {
        news_page(s, cursor, m->open_board, 0, JOB_NEW_PAGE);
        return;
    }
    if (m->scan_custom && m->scan_at >= m->scan_count) {
        ArticlePage empty = {0};
        mmm_render_news(s, &empty);
        return;
    }
    if (m->scan_custom && !m->continuous && !m->stream_paused &&
        (m->scan_index || m->scan_modes[m->scan_at] == MMM_SCAN_INDEX)) {
        OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
        if (q) {
            q->board = m->scan_boards[m->scan_at];
            q->cursor = cursor;
            q->scope = 1;
            mmm_submit(s, q, JOB_NEW_PAGE);
        }
    } else
        news_page(s, cursor, m->scan_custom ? m->scan_boards[m->scan_at] : 0, m->scan_custom,
                  JOB_NEW_PAGE);
}

void mmm_open_page(Session *s, uint32_t cursor) {
    news_page(s, cursor, mmm_view(s)->open_board, 0, JOB_OPEN_PAGE);
}

void mmm_off(Session *s, int skip) {
    const MmmUi *m = mmm_view(s);
    if (skip || !s->core.user || !m->sequence_read || !m->login_at) {
        session_core_close(&s->core);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'K';
        q->until = m->login_at;
        mmm_submit(s, q, JOB_OFF);
    }
}

/* Do not split a UTF-8 character across render calls. Even a malformed
 * run of continuation bytes must consume part of the report. */
static size_t report_chunk(const char *text, size_t remaining, size_t limit) {
    if (remaining <= limit) {
        return remaining;
    }
    size_t boundary = limit;
    while (boundary && ((unsigned char)text[boundary] & 0xc0) == 0x80) {
        boundary--;
    }
    return boundary ? boundary : limit;
}

void mmm_manage_result(Session *s, const char *text) {
    /* Core supplies authorized report records, including multiline article text. */
    size_t budget = BOARD_REPLY + DISPLAY_OUTPUT_MAX;
    while (*text && s->core.active && !s->core.closing) {
        size_t remaining = strcspn(text, "\r\n");
        size_t ending =
            text[remaining] == '\r' && text[remaining + 1] == '\n' ? 2 : (text[remaining] != 0);
        do {
            char piece[4097];
            char out[DISPLAY_OUTPUT_MAX];
            size_t n = report_chunk(text, remaining, sizeof(piece) - 1);
            memcpy(piece, text, n);
            piece[n] = '\0';
            text += n;
            remaining -= n;
            const DisplayMenuView menu = {.management_line = piece,
                                          .management_line_end = !remaining && ending};
            if (!session_display_render_menu(s, DISPLAY_MANAGE_RESULT, &menu, 1, out,
                                             sizeof(out)) ||
                strlen(out) > budget) {
                session_impl_queue_text(s,
                                        message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
                return;
            }
            budget -= strlen(out);
            session_impl_queue_text(s, out);
        } while (remaining && s->core.active && !s->core.closing);
        text += ending;
    }
}

void mmm_manage_menu(Session *s) {
    if (wani_active(s)) {
        wani_manage_menu(s);
        return;
    }
    if (!s->core.admin && !s->core.sigop) {
        mmm_bad_service_command(s);
        return;
    }
    if (session_display_emit(s, DISPLAY_MANAGEMENT_MENU))
        return;
    if (s->ui_binding.active == session_ui_mmm()) {
        mmm_manage_panel(s);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_MANAGEMENT_MENU, NULL);
}

int mmm_ui_manage_command(Session *s, const char *name, char *arg) {
    char op = 0;
    int action = 0;
    uint32_t id = 0, cursor = 0;
    const char *body = NULL;
    if (!s->core.admin && !s->core.sigop)
        return 0;
    if (!strcmp(name, "info") || !strcmp(name, "audit")) {
        if (*arg && !mmm_number(arg, &id))
            return 0;
        if (name[0] == 'i') {
            op = '!';
            action = 'i';
            if (!id)
                id = s->core.board;
        } else {
            op = 'A';
            id = id ? id : 1;
        }
    } else if (!strcmp(name, "hide") || !strcmp(name, "restore") || !strcmp(name, "inspect")) {
        if (!mmm_number(arg, &id))
            return 0;
        op = name[0];
    } else if (!strcmp(name, "group") || !strcmp(name, "ungroup")) {
        const char *group = mmm_number_tail(arg, MMM_FIELD_NUMBER, &id);
        if (!group || !mmm_number(group, &cursor)) {
            return 0;
        }
        op = '%';
        action = name[0] == 'g' ? 'G' : 'D';
    } else if (!s->core.admin)
        return 0;
    else if (!strcmp(name, "members") || !strcmp(name, "member") || !strcmp(name, "applications")) {
        if (*arg && !mmm_number(arg, &id))
            return 0;
        if (!strcmp(name, "applications")) {
            op = '%';
            action = 'P';
            cursor = id;
        } else if (!strcmp(name, "members")) {
            op = 'l';
            if (!id)
                id = 1;
        } else {
            if (!id)
                return 0;
            op = 't';
        }
    } else if (!strcmp(name, "approve") || !strcmp(name, "suspend") || !strcmp(name, "reinstate")) {
        if (!mmm_number(arg, &id))
            return 0;
        op = name[0] == 'a' ? '%' : name[0] == 's' ? 'x' : 'y';
        if (op == '%')
            action = 'A';
    } else if (!strcmp(name, "boardset") && *arg && mmm_ui_text_valid(arg, 1023)) {
        op = '!';
        action = 'b';
        body = arg;
    } else
        return 0;

    OperationRequest *q = mmm_request(s, op);
    if (q) {
        q->action = action;
        q->number = id;
        q->cursor = cursor;
        if (body)
            strcpy(q->body, body);
        mmm_submit(s, q, JOB_MANAGE);
    }
    return 1;
}

int mmm_named_service(Session *s, MmmScreen area, char *name, char *argument) {
    if ((area == MAIL_SCREEN || area == FILER_SCREEN) && !strcmp(name, "protocol")) {
        return mmm_ui_transfer_protocol(s, argument);
    }
    switch (area) {
    case MAIL_SCREEN:
        return mmm_ui_mail_command(s, name, argument);
    case FILER_SCREEN:
        return mmm_ui_filer_command(s, name, argument);
    case TERM_SCREEN:
        return mmm_ui_term_command(s, name, argument);
    case MANAGE_SCREEN:
        return mmm_ui_manage_command(s, name, argument);
    default:
        return 0;
    }
}

int mmm_service_line(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    if (m->screen == CHAT_SCREEN) {
        chat_line(s, text);
        return 1;
    }
    if (m->screen == TALK_SCREEN)
        return mmm_conference_line(s, text);
    if (m->screen < MAIL_SCREEN)
        return 0;
    if (!strcmp(text, ".") || !strcmp(text, "/")) {
        m->continuous = m->stream_paused = m->stream_is_board = 0;
        m->screen = MAIN_SCREEN;
        mmm_menu(s, 1);
        return 1;
    }
    if (!strcmp(text, "?")) {
        mmm_menu(s, 1);
        return 1;
    }
    char *arg = mmm_split_verb(text);
    uint32_t id;
    int handled = 0;
    switch (m->screen) {
    case GAMES_SCREEN:
        if (!*text || !strcmp(text, "list")) {
            mmm_games(s, 0);
            handled = 1;
        } else if ((!*arg && mmm_number(text, &id)) ||
                   (!strcmp(text, "play") && mmm_number(arg, &id))) {
            mmm_games(s, id);
            handled = 1;
        }
        break;
    case NEW_SCREEN:
        if (!strcmp(text, "c") && !*arg && m->stream_paused) {
            m->stream_paused = 0;
            m->continuous = 1;
            handled = 1;
        } else if (!strcmp(text, "more") && m->service_next) {
            mmm_new_page(s, m->service_next);
            handled = 1;
        } else if (!*arg && mmm_number(text, &id) && id <= m->row_count) {
            mmm_simple_operation(s, 'Z', 5, m->rows[id - 1], JOB_NEW_READ);
            handled = 1;
        }
        break;
    default:
        handled = mmm_named_service(s, m->screen, text, arg);
        break;
    }
    if (!handled)
        mmm_bad_service_command(s);
    return 1;
}

static void compose_mail(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    int resume = r->mail_action == 'O';
    if (!r->mail_to) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_DRAFT_MISSING, NULL);
        return;
    }
    mmm_clear_composition(m);
    m->mail_to = r->mail_to;
    m->mail_parent = r->mail_parent;
    if (resume) {
        m->mail_revision = r->mail_revision;
        m->attachments = r->mail_attachments;
        strcpy(m->title, r->draft_title);
        strcpy(m->body, r->draft_body);
        m->input = INPUT_EDITOR;
    } else {
        m->input = INPUT_TITLE;
        if (*r->draft_title) {
            const DisplayListRow suggestion = {.title = r->draft_title};
            session_display_menu_or_notice(s, DISPLAY_MMM_MAIL_SUGGESTED_TITLE,
                                           &(DisplayMenuView){.row = &suggestion});
        }
    }
}

static void show_mail(Session *s, const OperationResult *r, SessionResultView projection) {
    const OperationContent *item = projection.content;
    if (ktbbs_active(s)) {
        ktbbs_mail_read(s, item->id);
    }
    DisplayListRow row = {.id = item->id,
                          .title = item->title,
                          .author = item->author,
                          .recipient = item->recipient_name};
    session_display_menu_or_notice(s, DISPLAY_MAIL_MESSAGE_HEADING,
                                   &(DisplayMenuView){.row = &row});
    session_impl_queue_text(s, projection.body);
    for (unsigned i = 0; i < r->mail_attachments.count; i++) {
        const DisplayListRow attachment = {.id = r->mail_attachments.ids[i]};
        session_display_menu_or_notice(s, DISPLAY_MAIL_MESSAGE_ATTACHMENT,
                                       &(DisplayMenuView){.row = &attachment});
    }
}

void mmm_mail_result(Session *s, const OperationResult *r, SessionResultView projection) {
    MmmUi *m = mmm_state(s);
    const OperationPage *page = projection.page;
    if (r->mail_action == 'B' || r->mail_action == 'Q' || r->mail_action == 'O') {
        compose_mail(s, r);
    } else if (page && page->kind == OPERATION_PAGE_MAIL) {
        const MailPage *mail = &page->data.mail;
        m->service_next = mail->next;
        if (ktbbs_active(s)) {
            ktbbs_mail_page(s, mail);
        }
        DisplayListRow rows[DISPLAY_LIST_MAX];
        session_display_mail_rows(mail, rows);
        DisplayListView view = {.next = mail->next, .mail_sent = m->mail_mode == MAIL_LIST_SENT};
        if (!session_display_emit_list(s, DISPLAY_MAIL_ROWS, view, rows, mail->count)) {
            session_display_unavailable(s);
        }
    } else if (projection.content && projection.content->kind == 2) {
        show_mail(s, r, projection);
    } else if (r->mail_action == 'S') {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_SENT, NULL);
    } else if (r->mail_action == 'W') {
        m->mail_revision = r->mail_revision;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_DRAFT_SAVED, NULL);
    } else if (r->mail_action == 'A') {
        m->attachments = r->mail_attachments;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_ATTACHMENTS_UPDATED, NULL);
    } else if (r->mail_action == 'U') {
        if (r->mail_notify_deny) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NOTIFY_OFF, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NOTIFY_ON, NULL);
        }
    } else if (r->mail_action == 'K') {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_RETRACTED, NULL);
    } else if (r->mail_action == 'D') {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_DELETED, NULL);
    } else if (page && page->kind == OPERATION_PAGE_MAIL_FILES) {
        const MailFilePage *files = &page->data.mail_files;
        DisplayListRow rows[DISPLAY_LIST_MAX];
        session_display_attachment_rows(files, rows);
        if (!session_display_emit_list(s, DISPLAY_ATTACHMENT_ROWS,
                                       (DisplayListView){.next = files->next}, rows,
                                       files->count)) {
            session_display_unavailable(s);
        }
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NO_UNREAD, NULL);
    }
}

void mmm_mail_batch_result(Session *s, const OperationFeedback *feedback) {
    if (feedback->mail_batch && feedback->count && feedback->count <= BATCH_CAPACITY) {
        BatchIds files = {.count = feedback->count};
        char text[180];
        memcpy(files.ids, feedback->ids, files.count * sizeof(files.ids[0]));
        if (batch_format_ids(&files, text, sizeof(text))) {
            mmm_ui_transfer(s, MAIL_SEND_BATCH, 0, text);
            return;
        }
    }
    if (!session_display_emit_transfer(s, DISPLAY_TRANSFER_NO_ATTACHMENTS, NULL))
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MAIL_NO_ATTACHMENTS, NULL);
}

int mmm_render_vault_files(Session *s, const VaultQueryFiles *files) {
    DisplayListRow rows[DISPLAY_LIST_MAX];
    session_display_vault_rows(files, rows);
    return session_display_emit_list(s, DISPLAY_FILE_ROWS, (DisplayListView){.next = files->next},
                                     rows, files->count);
}

static void file_directories(Session *s, const VaultQueryChildren *children, const char *path) {
    const int numbered = ktbbs_active(s);
    if (numbered)
        ktbbs_remember_file_children(s, children);
    DisplayListRow rows[DISPLAY_DIRECTORY_MAX];
    for (size_t i = 0; i < children->count; i++) {
        const VaultQueryChild *child = &children->rows[i];
        rows[i] = (DisplayListRow){.title = child->name,
                                   .description = child->display,
                                   .number = numbered ? (unsigned)i + 1 : 0};
    }
    DisplayListView view = {.path = *path ? path : "/", .next = children->next};
    if (!session_display_emit_list(s, DISPLAY_DIRECTORY_ROWS, view, rows, children->count))
        session_display_unavailable(s);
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
        int selected = batch_add_sized(&m->files, file->entry.id,
                                       ln_limit("BATCH_FILES", BATCH_CAPACITY), file->entry.size);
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

void mmm_file_result(Session *s, const OperationResult *r, const OperationPage *page, int add) {
    MmmUi *m = mmm_state(s);
    if (!page) {
        if (r->feedback.page_found) {
            m->service_next = r->feedback.page_next;
        }
        if (r->feedback.changed_file_action == VAULT_CMD_DELETE && r->feedback.changed_file_id) {
            const DisplayListRow row = {.id = r->feedback.changed_file_id};
            session_display_menu_or_notice(s, DISPLAY_GUIDE_FILE_REMOVED,
                                           &(DisplayMenuView){.row = &row});
        } else {
            session_display_unavailable(s);
        }
        return;
    }
    if (page->kind == OPERATION_PAGE_FILE_BOARD_INFO) {
        show_file_board(s, &page->data.file_board_info.board, page->data.file_board_info.extended);
    } else if (page->kind == OPERATION_PAGE_FILE_TEXT) {
        const OperationFileText *file = &page->data.file_text;
        if (file->size <= sizeof(file->text)) {
            char text[OPERATION_FILE_TEXT_BYTES + 1];
            memcpy(text, file->text, file->size);
            text[file->size] = 0;
            session_impl_queue_text(s, text);
            session_impl_queue_text(s, "\r\n");
            m->service_next = file->next;
        }
    } else if (page->kind == OPERATION_PAGE_FILES) {
        const VaultQueryFiles *files = &page->data.files;
        m->service_next = files->next;
        if (!mmm_render_vault_files(s, files)) {
            session_display_unavailable(s);
        }
    } else if (page->kind == OPERATION_PAGE_FILE_CHILDREN) {
        const VaultQueryChildren *children = &page->data.file_children;
        strcpy(m->file_path, m->requested_path);
        m->service_next = children->next;
        file_directories(s, children, m->file_path);
        if (big_model_active(s)) {
            big_model_menu(s, 0);
        } else if (s->ui_binding.active == session_ui_mmm() ||
                   s->ui_binding.active == session_ui_mash() || erika_active(s)) {
            mmm_menu(s, 1);
        }
    } else if (page->kind == OPERATION_PAGE_FILE_DETAIL) {
        file_detail_result(s, &page->data.file_detail, add);
    } else {
        session_display_unavailable(s);
    }
}

int mmm_chat_event(Session *s, const ChatEvent *e) {
    const MmmUi *m = mmm_view(s);
    int busy = session_secret(s) || m->input || m->application.step || s->core.pending;
    if (erika_active(s) && e->kind == 'I')
        return erika_chat_notice(s, e);
    if (vs_active(s)) {
        busy = busy || m->screen == NEW_SCREEN || !vs_ready(s) || s->connection.zmodem ||
               s->connection.zmodem_start || s->connection.door || s->connection.binary;
        if (e->kind == 'I' && busy)
            return vs_defer_telegram(s, e);
    }
    if ((e->kind == 'I' || e->kind == 'C') && busy)
        return 0;
    if (strchr("LJS", e->kind) && !m->chatting)
        return 1;
    /* MASH telegrams also have a sender acknowledgement outside the room. */
    if (e->kind == 'O' && !m->chatting && s->ui_binding.active != session_ui_mash() &&
        !big_model_active(s))
        return 1;
    if (!strchr("WISCJLOE", e->kind) || (e->kind == 'E' && !e->presence_end))
        return 1;
    char text[DISPLAY_OUTPUT_MAX];
    if (session_display_render_chat_event(s, e, text, sizeof(text)))
        session_impl_queue_text(s, text);
    else if (e->kind != 'E')
        return 0;
    if (!e->replay && e->connection != s->core.id &&
        (e->kind == 'I' || e->kind == 'S' || e->kind == 'C'))
        mmm_prompt(s);
    return s->core.active;
}

void mmm_sysop_call(Session *s, const char *reason) {
    char local[CHAT_TEXT + 3];
    if (!*reason) {
        if (!session_display_label(s, DISPLAY_GUIDE_SYSOP_CALL_DEFAULT, local, sizeof(local)) ||
            !chat_text_valid(local)) {
            session_display_unavailable(s);
            return;
        }
        reason = local;
    }
    if (chat_text_valid(reason))
        mmm_chat_request(s, 'C', 0, reason);
    else
        mmm_bad_service_command(s);
}

static void show_telegram_reception(Session *s, const ChatPreferences *settings) {
    session_display_menu_or_notice(
        s, settings->deny ? DISPLAY_GUIDE_TELEGRAMS_OFF : DISPLAY_GUIDE_TELEGRAMS_ON, NULL);
}

void mmm_chat_result(Session *s, const OperationResult *r, uint64_t now) {
    MmmUi *m = mmm_state(s);
    int ok = 0;
    switch (r->chat_action) {
    case 'J':
        m->chatting = 1;
        m->screen = CHAT_SCREEN;
        ok = chat_join_config(s->core.id, s->core.user, r->chat_login, r->chat_name,
                              session_chat_event, s, &r->chat_preferences);
        if (ok)
            mmm_menu(s, 1);
        else {
            m->chatting = 0;
            m->screen = MAIN_SCREEN;
        }
        break;
    case 'O':
        if (!session_display_emit(s, DISPLAY_ONLINE_HEADING) && big_model_active(s))
            session_display_menu_or_notice(s, DISPLAY_DIALOG_BIG_CONNECTIONS, NULL);
        chat_online(s->core.id);
        ok = 1;
        break;
    case 'S':
        ok = chat_say(s->core.id, r->text, now);
        break;
    case 'D':
        ok = chat_private_scoped(s->core.id, r->chat_target, r->chat_generation, r->text, now);
        if (erika_active(s)) {
            erika_telegram_result(s, ok);
            return;
        }
        break;
    case 'p':
        if (erika_active(s)) {
            show_telegram_reception(s, &r->chat_preferences);
            return;
        }
        if (s->ui_binding.active == session_ui_net_cock()) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_PREF_SAVED, NULL);
            return;
        }
        break;
    case 'P':
        if (big_model_active(s)) {
            show_telegram_reception(s, &r->chat_preferences);
            return;
        }
        break;
    case 'C':
        ok = chat_call(s->core.id, r->text, now);
        if (ok > 0)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SYSOP_NOTIFIED, NULL);
        else if (!ok) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SYSOP_ABSENT, NULL);
            return;
        }
        break;
    }
    if (ok <= 0)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_UNAVAILABLE, NULL);
}

void mmm_load_preferences(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    if (!r->preferences)
        return;
    if (big_model_active(s))
        ((BigModelUi *)m)->quiet = r->menu_mode == MEMBER_MENU_EXPERT;
    m->language = (Language)r->language;
    m->pager = r->pager;
    m->editor = r->editor_preference;
    m->ui_aux = r->ui_aux;
    if (r->columns && r->rows)
        session_dimensions(s, r->columns, r->rows);
}

void mmm_settings_summary(Session *s) {
    const DisplayMenuView settings = {.term_columns = s->connection.columns,
                                      .term_rows = s->connection.rows};
    session_display_menu_or_notice(s, DISPLAY_MMM_TERMINAL_SIZE, &settings);
}

void mmm_render_profile(Session *s, const OperationPage *page) {
    if (page && page->kind == OPERATION_PAGE_PROFILES) {
        const MemberProfilePage *profiles = &page->data.profiles;
        mmm_state(s)->profile_next = profiles->next;
        if (!profiles->count)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PROFILE_EMPTY, NULL);
        for (unsigned i = 0; i < profiles->count; i++) {
            const MemberProfileRow *row = &profiles->rows[i];
            const DisplayListRow view = {
                .id = row->user, .author = row->name, .title = row->handle};
            session_display_menu_or_notice(s, DISPLAY_PROFILE_MEMBER_ROW,
                                           &(DisplayMenuView){.row = &view});
        }
        return;
    }
    if (!page || page->kind != OPERATION_PAGE_PROFILE) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PROFILE_SAVED, NULL);
        return;
    }
    const MemberProfile *p = &page->data.profile;
    const DisplayListRow heading = {.id = p->user, .author = p->name};
    session_display_menu_or_notice(s, DISPLAY_PROFILE_MEMBER_HEADING,
                                   &(DisplayMenuView){.row = &heading});
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        const char *value = member_profile_value(p, i);
        if (*value) {
            const DisplayListRow field = {.title = profile_key(i), .description = value};
            session_display_menu_or_notice(s, DISPLAY_PROFILE_MEMBER_FIELD,
                                           &(DisplayMenuView){.row = &field});
        }
    }
}

void mmm_door_result(Session *s, const OperationResult *r, const OperationPage *page) {
    if (page && page->kind == OPERATION_PAGE_DOORS) {
        const DoorListing *listing = &page->data.doors;
        if (!session_display_emit_doors(s, listing, 0))
            session_display_unavailable(s);
        mmm_menu(s, 1);
    } else if (s->connection.door)
        session_impl_queue_text(s, r->text);
    else
        switch (r->feedback.door_error) {
        case DOOR_REQUEST_UNKNOWN:
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DOOR_UNKNOWN, NULL);
            break;
        case DOOR_REQUEST_DENIED:
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DOOR_DENIED, NULL);
            break;
        case DOOR_REQUEST_FULL:
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DOOR_FULL, NULL);
            break;
        default:
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DOOR_FAILED, NULL);
            break;
        }
}

void mmm_render_news(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    m->row_count = page->count;
    m->service_next = page->next;
    if (ktbbs_active(s))
        ((KtbbsUi *)s->ui_binding.state)->news_at = 0;
    if (m->scan_custom && !page->next && m->scan_at < m->scan_count) {
        mmm_next_scan_board(s);
        if (m->scan_at < m->scan_count)
            m->service_next = 1; /* First ID in the next board. */
    }
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        m->rows[i] = page->rows[i].id;
        rows[i] = (DisplayListRow){.article = &page->rows[i], .number = i + 1};
    }
    if (!session_display_emit_list(s, DISPLAY_SCAN_ROWS, (DisplayListView){.next = m->service_next},
                                   rows, page->count))
        session_display_unavailable(s);
    mmm_menu(s, 1);
}
