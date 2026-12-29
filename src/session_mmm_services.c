#define _POSIX_C_SOURCE 200809L
#include "session_mmm_internal.h"
#include "app_limits.h"
#include "utf8_scalar.h"
#include "session_display.h"
#include "display_line.h"
#include "terminal_limits.h"
#include "session_wani_bbs.h"
#include "mmm_input.h"
#include "member_fields.h"
#include "session_profile_request.h"
#include "preference_protocol.h"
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

_Static_assert(sizeof(((MmmUi *)0)->profile_filter) <= BOARD_TITLE + 1,
               "saved profile filter must fit the request");

void mmm_ui_profile_search(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        session_profile_page_request(q, m->profile_scope, m->profile_group, cursor,
                                     m->profile_filter);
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

static int profile_command(Session *s, const char *name, char *arg) {
    const MmmUi *m = mmm_view(s);
    if (!strcmp(name, "profile")) {
        mmm_profile(s, arg);
    } else if (!strcmp(name, "more") && !*arg && m->profile_next) {
        mmm_ui_profile_search(s, m->profile_next);
    } else if (!strcmp(name, "find") && *arg &&
               mmm_ui_text_valid(arg, sizeof(m->profile_filter) - 1)) {
        return mmm_profile_start(s, 0, arg, m->profile_group);
    } else if (!strcmp(name, "ingroup")) {
        uint32_t group;
        if (!mmm_number(arg, &group)) {
            return 0;
        }
        return mmm_profile_start(s, PROFILE_GROUP_SCOPE, "", group);
    } else if (!strcmp(name, "set") || !strcmp(name, "privacy") || !strcmp(name, "findfield")) {
        return profile_field_command(s, name, arg);
    } else {
        return 0;
    }
    return 1;
}

int mmm_ui_term_command(Session *s, char *name, char *arg) {
    MmmUi *m = mmm_state(s);
    if (!strcmp(name, "lang")) {
        LanguageCommandResult result = session_display_language_command(s, arg, &m->language);
        if (result != LANGUAGE_HANDLED) {
            session_display_menu_or_notice(
                s, result == LANGUAGE_SELECTED ? DISPLAY_LANGUAGE_CHANGED : DISPLAY_LANGUAGE_ERROR,
                NULL);
        }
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
    } else {
        return profile_command(s, name, arg);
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
    if (session_display_emit(s, DISPLAY_MANAGEMENT_MENU)) {
        return;
    }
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
        if (!*arg || !mmm_ui_text_valid(arg, BOARD_SETTING_BYTES)) {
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

void mmm_settings_summary(Session *s) {
    const DisplayMenuView settings = {.term_columns = s->connection.columns,
                                      .term_rows = s->connection.rows};
    session_display_menu_or_notice(s, DISPLAY_MMM_TERMINAL_SIZE, &settings);
}

void mmm_render_profile(Session *s, const OperationPage *page) {
    if (page && page->kind == OPERATION_PAGE_PROFILES) {
        const MemberProfilePage *profiles = &page->data.profiles;
        mmm_state(s)->profile_next = profiles->next;
        if (!profiles->count) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PROFILE_EMPTY, NULL);
        }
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
