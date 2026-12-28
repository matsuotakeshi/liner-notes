#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "vault_board_path.h"
#include "utf8_scalar.h"
#include "session_display.h"
#include "display_line.h"
#include "terminal_limits.h"
#include "session_big_model.h"
#include "session_wani_bbs.h"
#include "session_wwiv.h"
#include "session_erika_k.h"
#include "mmm_input.h"
#include "vault_commands.h"
#include "member_fields.h"
#include "batch_protocol.h"
#include "command_word.h"
#include "preference_protocol.h"
#include "runtime_limits.h"
#include "zmodem_host.h"
#include "date_filter.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

int mmm_password_step(Session *s, MmmPasswordChange *change, char *line, MmmPasswordStep step) {
    size_t length = strlen(line);
    PasswordAction action =
        password_flow_action(step.mode, 1, step.cancel, length, !strcmp(line, change->old_password),
                             !strcmp(line, change->new_password));
    int prompt = step.done_prompt;
    if (action == PASSWORD_STORE_OLD) {
        memcpy(change->old_password, line, length + 1);
        prompt = step.new_prompt;
    } else if (action == PASSWORD_STORE_NEW) {
        memcpy(change->new_password, line, length + 1);
        prompt = step.confirm_prompt;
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
    if (action != PASSWORD_STORE_OLD && action != PASSWORD_STORE_NEW) {
        OPENSSL_cleanse(change, sizeof(*change));
    }
    OPENSSL_cleanse(line, length);
    return prompt;
}

void mmm_bad_service_command(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_DIALOG_INVALID_ARGUMENT, NULL);
}

void mmm_activity_page(Session *s, uint32_t cursor, int all, MmmJob job) {
    OperationRequest *q = mmm_request(s, '!');
    if (q) {
        q->action = 'u';
        q->notes_unread = all;
        q->cursor = cursor;
        mmm_submit(s, q, job);
    }
}

int mmm_simple_operation(Session *s, char op, int action, uint32_t number, MmmJob job) {
    OperationRequest *q = mmm_scoped_request(s, op, action, number, 0);
    return mmm_submit(s, q, job);
}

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

void mmm_profile(Session *s, const char *arg) {
    if (!mmm_ui_text_valid(arg, 32)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = EXTRA_PROFILE;
        strcpy(q->username, arg);
        mmm_submit(s, q, JOB_PROFILE);
    }
}

int mmm_profile_start(Session *s, unsigned scope, const char *filter, uint32_t group) {
    MmmUi *m = mmm_state(s);
    size_t length = strlen(filter);
    if (length >= sizeof(m->profile_filter)) {
        return 0;
    }
    memcpy(m->profile_filter, filter, length + 1);
    m->profile_scope = scope;
    m->profile_group = group;
    mmm_ui_profile_search(s, 0);
    return 1;
}

void mmm_ui_profile_search(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = EXTRA_PROFILES;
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
    char *value = mmm_split_profile_field(arg);
    int field = profile_field(arg);
    if (field < 0 || !mmm_ui_text_valid(value, 320)) {
        return 0;
    }
    if (!strcmp(name, "findfield")) {
        return *value && mmm_profile_start(s, (unsigned)field + 1, value, m->profile_group);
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
        return mmm_profile_start(s, 0, arg, m->profile_group);
    } else if (!strcmp(name, "ingroup")) {
        uint32_t group;
        if (!mmm_number(arg, &group)) {
            return 0;
        }
        return mmm_profile_start(s, 100, "", group);
    } else if (!strcmp(name, "set") || !strcmp(name, "privacy") || !strcmp(name, "findfield")) {
        return profile_field_command(s, name, arg);
    } else {
        return 0;
    }
    return 1;
}

void mmm_games(Session *s, uint32_t id) {
    mmm_state(s)->screen = GAMES_SCREEN;
    mmm_simple_operation(s, '}', 'J', id, JOB_GAME);
}

/* Only an omitted number requests the list. Keep explicit zero invalid. */
void mmm_game_selection(Session *s, const char *argument) {
    uint32_t id;
    if (!mmm_number_or(argument, 0, &id)) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_games(s, id);
}

void mmm_off(Session *s, int skip) {
    const MmmUi *m = mmm_view(s);
    if (skip || !s->core.user || !m->sequence_read || !m->login_at) {
        session_core_close(&s->core);
        return;
    }
    OperationRequest *q = mmm_sequence_request(s, BOARD_NOTE_VIEW, 'K', m->login_at);
    mmm_submit(s, q, JOB_OFF);
}

void mmm_manage_result(Session *s, const char *text) {
    /* Core supplies authorized report records, including multiline article text. */
    size_t budget = BOARD_REPLY + DISPLAY_OUTPUT_MAX;
    while (*text && session_core_live(&s->core)) {
        DisplayLine line = display_line_span(text);
        size_t remaining = line.length;
        do {
            char piece[4097];
            char out[DISPLAY_OUTPUT_MAX];
            size_t n = utf8_copy_chunk(piece, sizeof(piece), text, remaining);
            text += n;
            remaining -= n;
            const DisplayMenuView menu = {.management_line = piece,
                                          .management_line_end = !remaining && line.ending};
            if (!session_display_render_menu(s, DISPLAY_MANAGE_RESULT, &menu, 1, out,
                                             sizeof(out)) ||
                strlen(out) > budget) {
                session_impl_queue_text(s,
                                        message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
                return;
            }
            budget -= strlen(out);
            session_impl_queue_text(s, out);
        } while (remaining && session_core_live(&s->core));
        text += line.ending;
    }
}

/* Navigation only. Each command keeps its own entry and denial rules. */
void mmm_ui_open_management(Session *s) {
    mmm_state(s)->screen = MANAGE_SCREEN;
    mmm_manage_menu(s);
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

typedef enum {
    MANAGE_NUMBER,
    MANAGE_CURRENT_BOARD,
    MANAGE_FIRST_PAGE,
    MANAGE_APPLICATIONS,
    MANAGE_GROUP,
    MANAGE_BOARD_TEXT
} ManagementArgument;

typedef struct {
    const char *name;
    char op;
    int action;
    ManagementArgument argument;
    int allow_sigop;
} ManagementCommand;

/* This selects UI commands only. The worker checks the actual target and scope. */
static const ManagementCommand *management_command(const SessionCore *core, const char *name) {
    static const ManagementCommand commands[] = {
        {"info", '!', 'i', MANAGE_CURRENT_BOARD, 1},
        {"audit", 'A', 0, MANAGE_FIRST_PAGE, 1},
        {"hide", 'h', 0, MANAGE_NUMBER, 1},
        {"restore", 'r', 0, MANAGE_NUMBER, 1},
        {"inspect", 'i', 0, MANAGE_NUMBER, 1},
        {"group", '%', 'G', MANAGE_GROUP, 1},
        {"ungroup", '%', 'D', MANAGE_GROUP, 1},
        {"members", 'l', 0, MANAGE_FIRST_PAGE, 0},
        {"member", 't', 0, MANAGE_NUMBER, 0},
        {"applications", '%', 'P', MANAGE_APPLICATIONS, 0},
        {"approve", '%', 'A', MANAGE_NUMBER, 0},
        {"suspend", 'x', 0, MANAGE_NUMBER, 0},
        {"reinstate", 'y', 0, MANAGE_NUMBER, 0},
        {"boardset", '!', 'b', MANAGE_BOARD_TEXT, 0},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const ManagementCommand *command = &commands[i];
        if ((core->admin || (core->sigop && command->allow_sigop)) &&
            !strcmp(name, command->name)) {
            return command;
        }
    }
    return NULL;
}

typedef struct {
    uint32_t number, cursor;
    const char *body;
} ManagementFields;

static int management_fields(ManagementArgument kind, const char *arg, uint32_t board,
                             ManagementFields *fields) {
    switch (kind) {
    case MANAGE_NUMBER:
        return mmm_number(arg, &fields->number);
    case MANAGE_CURRENT_BOARD:
        return mmm_number_or(arg, board, &fields->number);
    case MANAGE_FIRST_PAGE:
        return mmm_number_or(arg, 1, &fields->number);
    case MANAGE_APPLICATIONS:
        if (!mmm_number_or(arg, 0, &fields->number)) {
            return 0;
        }
        /* The legacy request carries the starting ID in both fields. */
        fields->cursor = fields->number;
        return 1;
    case MANAGE_GROUP: {
        const char *group = mmm_number_tail(arg, MMM_FIELD_NUMBER, &fields->number);
        return group && mmm_number(group, &fields->cursor);
    }
    case MANAGE_BOARD_TEXT:
        if (!*arg || !mmm_ui_text_valid(arg, 1023)) {
            return 0;
        }
        fields->body = arg;
        return 1;
    }
    return 0;
}

int mmm_ui_manage_command(Session *s, const char *name, char *arg) {
    const ManagementCommand *command = management_command(&s->core, name);
    ManagementFields fields = {0};
    if (!command || !management_fields(command->argument, arg, s->core.board, &fields)) {
        return 0;
    }

    /* Once recognized, allocation or submission failure must not redispatch the input. */
    OperationRequest *q = mmm_request(s, command->op);
    if (q) {
        q->action = command->action;
        q->number = fields.number;
        q->cursor = fields.cursor;
        if (fields.body) {
            strcpy(q->body, fields.body);
        }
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

/* In the games menu, "list" ignores its tail but "play" requires a number. */
static int game_command(Session *s, const char *name, const char *argument) {
    uint32_t id;
    if (!*name || !strcmp(name, "list")) {
        id = 0;
    } else if (!strcmp(name, "play")) {
        if (!mmm_number(argument, &id)) {
            return 0;
        }
    } else if (*argument || !mmm_number(name, &id)) {
        return 0;
    }
    mmm_games(s, id);
    return 1;
}

static int service_command(Session *s, MmmScreen screen, char *line) {
    char *argument = mmm_split_verb(line);
    switch (screen) {
    case GAMES_SCREEN:
        return game_command(s, line, argument);
    case NEW_SCREEN:
        return mmm_scan_command(s, line, argument);
    default:
        return mmm_named_service(s, screen, line, argument);
    }
}

int mmm_service_line(Session *s, char *text) {
    MmmUi *m = mmm_state(s);
    switch (m->screen) {
    case CHAT_SCREEN:
        mmm_chat_line(s, text);
        return 1;
    case TALK_SCREEN:
        return mmm_conference_line(s, text);
    case MAIN_SCREEN:
    case NOTES_SCREEN:
    case BOARD_SCREEN:
    case INDEX_SCREEN:
    case OPEN_SCREEN:
        /* The reader needs the original line, including case and separators. */
        return 0;
    default:
        break;
    }
    if (!strcmp(text, ".") || !strcmp(text, "/")) {
        m->continuous = m->stream_paused = m->stream_is_board = 0;
        m->screen = MAIN_SCREEN;
        mmm_menu(s, 1);
    } else if (!strcmp(text, "?")) {
        mmm_menu(s, 1);
    } else if (!service_command(s, m->screen, text)) {
        mmm_bad_service_command(s);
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
