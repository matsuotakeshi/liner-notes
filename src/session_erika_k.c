#include "session_erika_k.h"
#include "chat.h"
#include "menu.h"
#include "registration_policy.h"
#include "session_policy_core.h"
#include "vault_commands.h"
#include <errno.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int key(ErikaCommand c, const char *word) {
    return !strcmp(c.key, word);
}

const char *erika_date(uint64_t stamp, char out[32]) {
    time_t at = (time_t)stamp;
    if (stamp && at > 0 && (uint64_t)at == stamp) {
        const struct tm *local = localtime(&at);
        if (local && strftime(out, 32, "%Y/%m/%d %H:%M", local))
            return out;
    }
    return "-";
}

int erika_secret(const Session *s) {
    ErikaPrompt prompt = erika_view(s)->prompt;
    return prompt >= ERIKA_PASS_OLD && prompt <= ERIKA_PASS_REPEAT;
}

int erika_ready(const Session *s) {
    const ErikaUi *u = erika_view(s);
    return u->prompt == ERIKA_IDLE && !u->advance && !u->restore_settings;
}

int erika_prompt(Session *s) {
    const ErikaUi *u = erika_view(s);
    const MmmUi *m = &u->shared;
    if (u->restore_settings)
        return 1;
    DisplayScreen screen;
    if (!s->core.user && u->prompt == ERIKA_REGISTER_ID && !m->input)
        screen = DISPLAY_REGISTER_ID_PROMPT;
    else if (m->input == INPUT_LOGIN || (!s->core.user && !m->input))
        screen = DISPLAY_ID_PROMPT;
    else if (m->input == INPUT_PASSWORD)
        screen = DISPLAY_AUTH_PASSWORD_PROMPT;
    else if (m->input == INPUT_TITLE)
        screen = DISPLAY_EDITOR_TITLE_PROMPT;
    else if (m->input == INPUT_BODY)
        screen = DISPLAY_EDITOR_BODY_PROMPT;
    else if (m->input == INPUT_EDITOR)
        screen = DISPLAY_EDITOR_PROMPT;
    else if (m->input)
        return 0;
    else if (u->prompt == ERIKA_TELEGRAM)
        screen = DISPLAY_DIALOG_TELEGRAM_TEXT;
    else if (u->prompt == ERIKA_CALL_SCREEN)
        screen = DISPLAY_TELEGRAM_PROMPT;
    else if (u->prompt == ERIKA_CHAT_PICK)
        screen = DISPLAY_DIALOG_CHAT_ROOM;
    else if (u->prompt == ERIKA_BODY_MORE || u->prompt == ERIKA_THREAD_MORE)
        screen = DISPLAY_APPEND_PROMPT;
    else if (u->prompt == ERIKA_PASS_OLD)
        screen = DISPLAY_AUTH_PASSWORD_CURRENT;
    else if (u->prompt == ERIKA_PASS_NEW)
        screen = DISPLAY_AUTH_PASSWORD_NEW;
    else if (u->prompt == ERIKA_PASS_REPEAT)
        screen = DISPLAY_AUTH_PASSWORD_CONFIRM;
    else if (u->prompt == ERIKA_MAIL_TO)
        screen = DISPLAY_DIALOG_MAIL_TO;
    else if (u->prompt == ERIKA_DELETE_ARTICLE || u->prompt == ERIKA_DELETE_MAIL ||
             u->prompt == ERIKA_DELETE_FILE)
        screen = DISPLAY_DELETE_CONFIRM;
    else if (u->advance)
        return 1;
    else if (m->screen == NOTES_SCREEN) {
        const DisplayMenuView view = {.list = {.parent = m->parent}};
        session_display_menu_or_notice(s, DISPLAY_BOARD_SELECT_PROMPT, &view);
        return 1;
    } else {
        mmm_area_prompt(s, m->screen);
        return 1;
    }
    session_display_menu_or_notice(s, screen, NULL);
    return 1;
}

static void call_menu(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_TELEGRAM_MENU, NULL);
}

void erika_menu(Session *s, int requested) {
    const ErikaUi *u = erika_view(s);
    const MmmUi *m = &u->shared;
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        if (members_registration_mode() != 2)
            session_display_menu_or_notice(s, DISPLAY_REGISTRATION_HINT, NULL);
        return;
    }
    if (u->prompt == ERIKA_CALL_SCREEN) {
        call_menu(s);
        return;
    }
    if (u->prompt == ERIKA_CHAT_PICK) {
        session_display_menu_or_notice(s, DISPLAY_CHAT_ROOM_MENU, NULL);
        return;
    }
    DisplayMenuView view = {
        .reading = {.title = m->board_title,
                    .children = m->board_has_children,
                    .parent = m->parent != 0,
                    .more = m->screen == INDEX_SCREEN ? u->index_next != 0 : m->next != 0},
        .file_path = m->file_path};
    DisplayScreen screen;
    switch (m->screen) {
    case MAIN_SCREEN:
        if (requested || !(u->flags & ERIKA_QUIET)) {
            session_display_menu_or_notice(
                s, DISPLAY_MAIN_MENU,
                &(DisplayMenuView){.title_emphasis = (u->flags & ERIKA_ANSI) != 0});
            mmm_extensions_hint(s);
            session_ui_menu_hint(s);
        }
        return;
    case NOTES_SCREEN:
        screen = DISPLAY_BOARD_LIST;
        break;
    case BOARD_SCREEN:
        screen = DISPLAY_BOARD_MENU;
        break;
    case INDEX_SCREEN:
        screen = DISPLAY_ARTICLE_INDEX_MENU;
        break;
    case OPEN_SCREEN:
        screen = DISPLAY_READER_MENU;
        break;
    case MAIL_SCREEN:
        screen = DISPLAY_MAIL_MENU;
        break;
    case FILER_SCREEN:
        screen = DISPLAY_FILES_MENU;
        break;
    case CHAT_SCREEN:
        screen = DISPLAY_CHAT_MENU;
        break;
    case TERM_SCREEN:
        screen = DISPLAY_SETTINGS_MENU;
        break;
    case GAMES_SCREEN:
        screen = DISPLAY_GAMES_MENU;
        break;
    case MANAGE_SCREEN:
        if (!mmm_custom_submenu(s, m->screen))
            mmm_manage_panel(s);
        return;
    case TALK_SCREEN:
        if (!mmm_custom_submenu(s, m->screen))
            mmm_conference_menu(s);
        return;
    default:
        return;
    }
    session_display_menu_or_notice(s, screen, &view);
    mmm_extensions_hint(s);
}

void erika_help(Session *s, const char *topic) {
    (void)topic;
    erika_menu(s, 1);
    session_display_menu_or_notice(s, DISPLAY_UI_HELP_DETAILS, NULL);
}

void erika_editor_help(Session *s) {
    session_display_menu_or_notice(s, DISPLAY_EDITOR_HELP, NULL);
}

static int save_flags(Session *s, unsigned mask, int set) {
    const ErikaUi *u = erika_view(s);
    OperationRequest *q = mmm_request(s, BOARD_ERIKA);
    if (!q)
        return 0;
    q->action = ERIKA_MODE_SAVE;
    q->number = set ? u->flags | mask : u->flags & ~mask;
    return mmm_submit(s, q, JOB_ERIKA_SETTINGS);
}

void erika_enter(Session *s, const OperationResult *result) {
    ErikaUi *u = erika_state(s);
    u->shared.screen = MAIN_SCREEN;
    u->prompt = ERIKA_IDLE;
    u->peer = 0;
    u->peer_generation = 0;
    erika_stop(s);
    u->restore_settings = 1;
    if (result) {
        char date[32];
        const DisplayMenuView view = {.previous_login = erika_date(s->core.previous_login, date)};
        session_display_wrapped_menu(s, DISPLAY_ERIKA_PREVIOUS_ACCESS, &view);
        if (result->mail_notice)
            session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_NEW_MAIL, NULL);
        session_display_station(s, DISPLAY_SYSTEM_NEWS, login_text(1));
        erika_restore_settings(s);
    }
}

void erika_restore_settings(Session *s) {
    ErikaUi *u = erika_state(s);
    if (!u->restore_settings || s->core.pending || !s->core.active || s->core.closing)
        return;
    /* The UI selector may still be saving the member's chosen adapter. */
    u->restore_settings = 0;
    OperationRequest *q = mmm_request(s, BOARD_ERIKA);
    if (q) {
        q->action = ERIKA_MODE_LOAD;
        if (mmm_submit(s, q, JOB_ERIKA_SETTINGS))
            return;
    }
    erika_menu(s, 0);
    mmm_prompt(s);
}

static void connections(Session *s) {
    ErikaUi *u = erika_state(s);
    chat_presence(s->core.id, s->core.user, 0, &u->connections);
    if (!session_display_emit_peers(s, u->connections.rows, u->connections.count, 0))
        session_display_unavailable(s);
}

static void call_open(Session *s) {
    erika_stop(s);
    ErikaUi *u = erika_state(s);
    if (u->shared.screen != CHAT_SCREEN)
        u->call_return = u->shared.screen;
    u->shared.screen = MAIN_SCREEN;
    u->prompt = ERIKA_CALL_SCREEN;
    u->peer = 0;
    u->peer_generation = 0;
    call_menu(s);
    connections(s);
}

static void receive_setting(Session *s, char *arg) {
    OperationRequest *q = mmm_request(s, '&');
    if (!q)
        return;
    ErikaCommand c = erika_k_command(arg);
    if (*c.argument || (*c.key && !key(c, "ON") && !key(c, "OFF"))) {
        mmm_bad_service_command(s);
        return;
    }
    q->action = 'p';
    q->number = key(c, "ON")    ? CHAT_PREF_RECEIVE_ON
                : key(c, "OFF") ? CHAT_PREF_RECEIVE_OFF
                                : CHAT_PREF_QUERY;
    mmm_submit(s, q, JOB_CHAT);
}

/* Use the generation from the displayed list, even if the line has since been reused. */
static const ChatPresenceRow *telegram_peer(const Session *s, ErikaCommand command) {
    const char *digits = command.key[0] == '#' ? command.key + 1 : command.key;
    if (!*digits || *command.argument || digits[strspn(digits, "0123456789")]) {
        return NULL;
    }
    errno = 0;
    unsigned long id = strtoul(digits, NULL, 10);
    if (errno || id == s->core.id) {
        return NULL;
    }
    const ChatPresence *list = &erika_view(s)->connections;
    for (unsigned i = 0; i < list->count; i++) {
        const ChatPresenceRow *row = &list->rows[i];
        if (row->connection == id && row->accepts_telegram) {
            return row;
        }
    }
    return NULL;
}

static void telegram_input(Session *s, const char *line) {
    ErikaUi *u = erika_state(s);
    if (*line && !chat_text_valid(line)) {
        mmm_bad_service_command(s);
        return;
    }
    u->prompt = ERIKA_CALL_SCREEN;
    if (*line) {
        mmm_chat_submit(s, 'D', u->peer, u->peer_generation, line);
    }
    u->peer = 0;
    u->peer_generation = 0;
}

static void call_input(Session *s, ErikaCommand c) {
    ErikaUi *u = erika_state(s);
    if ((key(c, ".") || key(c, "/")) && !*c.argument) {
        u->prompt = ERIKA_IDLE;
        u->shared.screen = key(c, ".") ? u->call_return : MAIN_SCREEN;
        erika_menu(s, 0);
    } else if (!*c.key || key(c, "WHO") || (key(c, "P") && !*c.argument)) {
        connections(s);
    } else if (key(c, "H") || key(c, "?") || key(c, "HELP")) {
        erika_help(s, NULL);
    } else if (key(c, "X") && !*c.argument) {
        u->prompt = ERIKA_CHAT_PICK;
        erika_menu(s, 1);
    } else if (key(c, "P")) {
        if (chat_memo(s->core.id, c.argument)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_PROFILE_CHANGED, NULL);
        } else {
            mmm_bad_service_command(s);
        }
    } else if (key(c, "S")) {
        receive_setting(s, c.argument);
    } else if ((key(c, "A") || key(c, "B")) && !*c.argument) {
        save_flags(s, ERIKA_BELL, key(c, "B"));
    } else {
        const ChatPresenceRow *peer = telegram_peer(s, c);
        if (!peer) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_CALL_REFRESH, NULL);
            return;
        }
        u->peer = peer->connection;
        u->peer_generation = peer->generation;
        u->prompt = ERIKA_TELEGRAM;
    }
}

int erika_chat_notice(Session *s, const ChatEvent *event) {
    const ErikaUi *u = erika_view(s);
    if (u->shared.input || u->shared.application.step || erika_secret(s) ||
        u->prompt == ERIKA_TELEGRAM || u->advance || s->core.pending || s->connection.zmodem ||
        s->connection.zmodem_start || s->connection.binary || s->connection.door)
        return 0;
    const DisplayPeerView sender = {.connection = event->connection, .name = event->name};
    const DisplayMenuView view = {.peer = &sender,
                                  .telegram_text = event->text,
                                  .telegram_bell = (u->flags & ERIKA_BELL) != 0};
    if (!session_display_emit_menu(s, DISPLAY_ERIKA_INCOMING_TELEGRAM, &view))
        return 0;
    mmm_prompt(s);
    return s->core.active;
}

void erika_telegram_result(Session *s, int result) {
    if (result > 0)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_DELIVERED, NULL);
    else if (result == -3)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_REFUSED, NULL);
    else if (result == -2)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_NOT_DELIVERED, NULL);
    else if (result == -1)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_RATE_LIMIT, NULL);
    else
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_REJECTED, NULL);
}

static void home(Session *s) {
    ErikaUi *u = erika_state(s);
    erika_stop(s);
    u->shared.screen = MAIN_SCREEN;
    u->prompt = ERIKA_IDLE;
    erika_menu(s, 0);
}

static int send_mail(Session *s, char *name) {
    if (!*name) {
        erika_state(s)->prompt = ERIKA_MAIL_TO;
        return 1;
    }
    return mmm_ui_mail_command(s, "send", name);
}

static int mail_line(Session *s, ErikaCommand c) {
    MmmUi *m = mmm_state(s);
    uint32_t id;
    if (key(c, "MAIL") || key(c, "MX") || key(c, "3")) {
        if (*c.argument)
            return 0;
        m->screen = MAIL_SCREEN;
        return mmm_ui_mail_command(s, "inbox", c.argument);
    }
    if (key(c, "MR")) {
        m->screen = MAIL_SCREEN;
        return mmm_ui_mail_command(s, "read", c.argument);
    }
    if (key(c, "MW")) {
        m->screen = MAIL_SCREEN;
        return send_mail(s, c.argument);
    }
    if (key(c, "MKILL") && erika_k_number(c.argument, &id) && id) {
        m->screen = MAIL_SCREEN;
        ErikaUi *u = erika_state(s);
        u->target = id;
        u->prompt = ERIKA_DELETE_MAIL;
        return 1;
    }
    if (m->screen != MAIL_SCREEN)
        return 0;
    if (key(c, "UNREAD"))
        return mmm_ui_mail_command(s, "unread", c.argument);
    if (key(c, "SENT"))
        return mmm_ui_mail_command(s, "sent", c.argument);
    if (key(c, "REPLY"))
        return mmm_ui_mail_command(s, "reply", c.argument);
    if (key(c, "MORE"))
        return mmm_ui_mail_command(s, "more", c.argument);
    return 0;
}

static int file_line(Session *s, ErikaCommand c) {
    MmmUi *m = mmm_state(s);
    uint32_t id;
    if (key(c, "FM") || (key(c, "2") && m->screen == MAIN_SCREEN)) {
        if (*c.argument)
            return 0;
        m->screen = FILER_SCREEN;
        m->service_next = 0;
        mmm_file_enter(s, m->file_path);
        return 1;
    }
    static const struct {
        const char *key, *action;
    } commands[] = {{"FJ", "cd"},     {"FX", "list"},   {"FR", "info"},      {"FW", "put"},
                    {"BAT", "batch"}, {"FIND", "find"}, {"MORE", "more"},    {"ADD", "add"},
                    {"GET", "get"},   {"TEXT", "text"}, {"UNLOCK", "unlock"}};
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (!key(c, commands[i].key) || (i >= 5 && m->screen != FILER_SCREEN))
            continue;
        m->screen = FILER_SCREEN;
        return mmm_ui_filer_command(s, commands[i].action, c.argument);
    }
    if (key(c, "FKILL") && erika_k_number(c.argument, &id) && id) {
        m->screen = FILER_SCREEN;
        ErikaUi *u = erika_state(s);
        u->target = id;
        u->prompt = ERIKA_DELETE_FILE;
        return 1;
    }
    return 0;
}

static int settings(Session *s, ErikaCommand c) {
    ErikaCommand value = erika_k_command(c.argument);
    MmmUi *m = mmm_state(s);
    if (key(c, "LANG") && !*value.argument) {
        if (key(value, "JA"))
            m->language = LANGUAGE_JA;
        else if (key(value, "EN"))
            m->language = LANGUAGE_EN;
        else
            return 0;
        erika_menu(s, 1);
    } else if ((key(c, "PAGER") || key(c, "ANSI")) && !*value.argument &&
               (key(value, "ON") || key(value, "OFF"))) {
        if (key(c, "ANSI"))
            return save_flags(s, ERIKA_ANSI, key(value, "ON"));
        m->pager = key(value, "ON");
    } else if (key(c, "MENU") && !*value.argument && (key(value, "FULL") || key(value, "QUIET")))
        return save_flags(s, ERIKA_QUIET, key(value, "QUIET"));
    else if (key(c, "SIZE"))
        return mmm_ui_term_command(s, "size", c.argument);
    else if (key(c, "SAVE") && !*c.argument)
        return mmm_ui_term_command(s, "save", c.argument);
    else if (key(c, "LOAD") && !*c.argument)
        return mmm_ui_term_command(s, "load", c.argument);
    else
        return 0;
    return 1;
}

static void submit_deletion(Session *s, ErikaPrompt prompt, uint32_t target) {
    if (prompt == ERIKA_DELETE_MAIL) {
        mmm_simple_operation(s, 'm', 'D', target, JOB_MAIL);
    } else if (prompt == ERIKA_DELETE_FILE) {
        mmm_simple_operation(s, 'Y', VAULT_CMD_DELETE, target, JOB_FILES);
    } else if (prompt == ERIKA_DELETE_ARTICLE) {
        OperationRequest *q = mmm_request(s, 'Z');
        if (q) {
            q->action = 1;
            q->number = target;
            q->cursor = 1;
            mmm_submit(s, q, JOB_NOTE_CHANGE);
        }
    }
}

/* A prompt consumes the whole line, including cancellation and invalid replies. */
static int prompt_input(Session *s, ErikaCommand c, char *line) {
    ErikaUi *u = erika_state(s);
    ErikaPrompt prompt = u->prompt;
    switch (prompt) {
    case ERIKA_MAIL_TO:
        u->prompt = ERIKA_IDLE;
        if (*c.key && !key(c, "/CANCEL") && !send_mail(s, line)) {
            mmm_bad_service_command(s);
        }
        break;
    case ERIKA_DELETE_ARTICLE:
    case ERIKA_DELETE_MAIL:
    case ERIKA_DELETE_FILE:
        u->prompt = ERIKA_IDLE;
        if (key(c, "Y") && !*c.argument) {
            submit_deletion(s, prompt, u->target);
        }
        u->target = 0;
        break;
    case ERIKA_TELEGRAM:
        telegram_input(s, line);
        break;
    case ERIKA_CHAT_PICK:
        if (!*c.key) {
            u->prompt = ERIKA_CALL_SCREEN;
        } else if (key(c, "0") && !*c.argument) {
            u->prompt = ERIKA_IDLE;
            mmm_chat_request(s, 'J', 0, "");
        } else {
            mmm_bad_service_command(s);
        }
        break;
    case ERIKA_CALL_SCREEN:
        call_input(s, c);
        break;
    default:
        return 0;
    }
    return 1;
}

void erika_password(Session *s, char *line) {
    ErikaUi *u = erika_state(s);
    int mode = u->prompt == ERIKA_PASS_OLD ? 'o' : u->prompt == ERIKA_PASS_NEW ? 'p' : 'c';
    size_t size = strlen(line);
    PasswordAction action =
        password_flow_action(mode, 1, !strcmp(line, "/CANCEL"), size,
                             !strcmp(line, u->old_password), !strcmp(line, u->new_password));
    if (action == PASSWORD_STORE_OLD) {
        memcpy(u->old_password, line, size + 1);
        u->prompt = ERIKA_PASS_NEW;
    } else if (action == PASSWORD_STORE_NEW) {
        memcpy(u->new_password, line, size + 1);
        u->prompt = ERIKA_PASS_REPEAT;
    } else {
        if (action == PASSWORD_CHANGE) {
            OperationRequest *q = mmm_request(s, 'k');
            if (q) {
                strcpy(q->password, u->old_password);
                strcpy(q->new_password, u->new_password);
                mmm_submit(s, q, JOB_ERIKA_ACTIVITY);
            }
        } else if (action != PASSWORD_CANCEL)
            session_display_menu_or_notice(s, DISPLAY_DIALOG_PASSWORD_NOT_CHANGED, NULL);
        OPENSSL_cleanse(u->old_password, sizeof(u->old_password));
        OPENSSL_cleanse(u->new_password, sizeof(u->new_password));
        u->prompt = ERIKA_IDLE;
    }
    OPENSSL_cleanse(line, size);
}

int erika_sysop_editor_send(Session *s) {
    ErikaUi *u = erika_state(s);
    MmmUi *m = &u->shared;
    if (!u->sysop_mail)
        return 0;
    if (!*m->body)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BODY_REQUIRED, NULL);
    else {
        OperationRequest *q = mmm_request(s, '?');
        if (q) {
            q->action = 'M';
            strcpy(q->title, m->title);
            strcpy(q->body, m->body);
            mmm_submit(s, q, JOB_ERIKA_SYSOP_MAIL);
        }
    }
    return 1;
}

static void sign_in_input(Session *s, ErikaCommand c, char *line) {
    ErikaUi *u = erika_state(s);
    int noarg = !*c.argument;
    if (u->prompt == ERIKA_REGISTER_ID) {
        u->prompt = ERIKA_IDLE;
        if (*c.key && !key(c, "/CANCEL")) {
            mmm_ui_auth_start(s, line, AUTH_REGISTER);
        }
    } else if (key(c, "0")) {
        if (noarg && !members_auto_ids() && members_registration_mode() != 2) {
            u->prompt = ERIKA_REGISTER_ID;
        } else {
            mmm_ui_auth_start(s, c.argument, AUTH_REGISTER);
        }
    } else if ((key(c, "9") || key(c, "BYE")) && noarg) {
        mmm_off(s, 1);
    } else if (key(c, "H") || key(c, "?") || key(c, "HELP")) {
        erika_menu(s, 1);
    } else if (key(c, "LOGIN") || key(c, "REGISTER") || !*c.key) {
        mmm_ui_shared_command(s, line);
    } else if (noarg) {
        mmm_ui_auth_start(s, line, AUTH_LOGIN);
    } else {
        mmm_bad_service_command(s);
    }
}

/* These screens own the line. In chat, even a main menu key can be text. */
static int shared_input(Session *s, ErikaCommand c, char *line) {
    MmmUi *m = &erika_state(s)->shared;
    switch (m->screen) {
    case CHAT_SCREEN:
        if (key(c, "..") || key(c, ".") || key(c, "/") || key(c, "/LEAVE")) {
            m->chatting = 0;
            chat_leave(s->core.id);
            call_open(s);
            return 1;
        }
        break;
    case TALK_SCREEN:
    case MANAGE_SCREEN:
    case GAMES_SCREEN:
        if ((key(c, "/") || key(c, ".")) && !*c.argument) {
            home(s);
            return 1;
        }
        break;
    default:
        return 0;
    }
    mmm_ui_shared_command(s, line);
    return 1;
}

static int direct_command(Session *s, ErikaCommand c, char *line) {
    ErikaUi *u = erika_state(s);
    MmmUi *m = &u->shared;
    int noarg = !*c.argument;
    int main_menu = m->screen == MAIN_SCREEN;
    if ((key(c, "/") || key(c, "GUIDE")) && noarg) {
        home(s);
        if (key(c, "GUIDE") && (u->flags & ERIKA_QUIET)) {
            save_flags(s, ERIKA_QUIET, 0);
        }
    } else if ((key(c, "H") || key(c, "HELP") || key(c, "?")) && noarg) {
        erika_help(s, NULL);
    } else if (key(c, "M") && noarg && m->screen == NOTES_SCREEN) {
        mmm_ui_boards(s, 0);
    } else if ((key(c, "BYE") || (main_menu && key(c, "9"))) && noarg) {
        mmm_off(s, 1);
    } else if (key(c, "UI")) {
        mmm_ui_choose_profile(s, c.argument);
    } else if (key(c, "DRAFT")) {
        mmm_ui_note_draft_command(s, c.argument);
    } else if (key(c, "LOGOUT") || key(c, "TALK")) {
        mmm_ui_shared_command(s, line);
    } else if (main_menu && noarg && key(c, "1")) {
        m->parent = 0;
        m->depth = 0;
        u->map = 0;
        mmm_ui_boards(s, 0);
    } else if (board_feature_enabled("chat") && noarg &&
               (key(c, "CALL") || key(c, "C") || key(c, "WHO") || (main_menu && key(c, "4")))) {
        call_open(s);
    } else if (board_feature_enabled("chat") && key(c, "CHAT") && noarg) {
        u->call_return = m->screen;
        u->prompt = ERIKA_CHAT_PICK;
        erika_menu(s, 1);
    } else if (board_feature_enabled("mail") && main_menu && key(c, "7") && noarg) {
        mmm_clear_composition(m);
        u->sysop_mail = 1;
        m->screen = MAIL_SCREEN;
        m->input = INPUT_TITLE;
    } else if ((key(c, "MODE") || (main_menu && key(c, "6"))) && noarg) {
        mmm_ui_open_setup(s);
    } else if (key(c, "PASS") && noarg) {
        u->prompt = ERIKA_PASS_OLD;
    } else if (key(c, "PROF")) {
        mmm_profile(s, c.argument);
    } else if (key(c, "MEMB") && noarg) {
        m->profile_scope = 0;
        m->profile_filter[0] = 0;
        mmm_ui_profile_search(s, 0);
    } else if (key(c, "V") &&
               (noarg || (key(erika_k_command(c.argument), "+") && u->activity_next))) {
        OperationRequest *q = mmm_request(s, '!');
        if (q) {
            q->action = 'u';
            q->cursor = noarg ? 0 : u->activity_next;
            mmm_submit(s, q, JOB_ERIKA_ACTIVITY);
        }
    } else {
        return 0;
    }
    return 1;
}

static int service_command(Session *s, ErikaCommand c) {
    MmmUi *m = &erika_state(s)->shared;
    if (key(c, "PROTOCOL") && (m->screen == FILER_SCREEN || m->screen == TERM_SCREEN) &&
        mmm_ui_transfer_protocol(s, c.argument)) {
        return 1;
    }
    if (m->screen == TERM_SCREEN && settings(s, c)) {
        return 1;
    }
    /* A number in a forum belongs to that forum, not the main menu. */
    if (board_feature_enabled("mail") && (m->screen == MAIN_SCREEN || !key(c, "3")) &&
        mail_line(s, c)) {
        return 1;
    }
    if (board_feature_enabled("vault") && file_line(s, c)) {
        return 1;
    }
    switch (m->screen) {
    case MAIN_SCREEN:
    case NOTES_SCREEN:
    case BOARD_SCREEN:
    case INDEX_SCREEN:
    case OPEN_SCREEN:
        return erika_board_line(s, c);
    default:
        return 0;
    }
}

void erika_line(Session *s, char *line) {
    ErikaCommand c = erika_k_command(line);
    erika_state(s)->sysop_mail = 0;
    if (!s->core.user) {
        sign_in_input(s, c, line);
        return;
    }
    if (erika_bookmark_line(s, c) || prompt_input(s, c, line) || shared_input(s, c, line)) {
        return;
    }
    if (!direct_command(s, c, line) && !service_command(s, c)) {
        mmm_bad_service_command(s);
    }
}

void erika_result(Session *s, MmmJob job, const OperationResult *r, SessionResultView view) {
    ErikaUi *u = erika_state(s);
    if (erika_board_result(s, job, r, view))
        return;
    if (view.status != SESSION_RESULT_OK) {
        if (job == JOB_ERIKA_SETTINGS)
            erika_menu(s, 0);
        return;
    }
    if (job == JOB_ERIKA_SETTINGS &&
        (r->service_action == ERIKA_MODE_LOAD || r->service_action == ERIKA_MODE_SAVE)) {
        unsigned old = u->flags;
        u->flags = r->service_number & ERIKA_MODE_MASK;
        if (r->service_action == ERIKA_MODE_LOAD)
            erika_menu(s, 0);
        else if ((old ^ u->flags) & ERIKA_BELL)
            session_display_menu_or_notice(s,
                                           u->flags & ERIKA_BELL ? DISPLAY_GUIDE_ERIKA_BELL_ON
                                                                 : DISPLAY_GUIDE_ERIKA_BELL_OFF,
                                           NULL);
        else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_SETTINGS_SAVED, NULL);
            if ((old & ERIKA_QUIET) && !(u->flags & ERIKA_QUIET) && u->shared.screen == MAIN_SCREEN)
                erika_menu(s, 1);
        }
    } else if (job == JOB_ERIKA_SYSOP_MAIL) {
        u->sysop_mail = 0;
        mmm_clear_composition(&u->shared);
        u->shared.input = INPUT_NONE;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SYSOP_MAIL_SENT, NULL);
    } else if (job == JOB_ERIKA_ACTIVITY) {
        if (r->password_changed)
            session_display_menu_or_notice(s, DISPLAY_DIALOG_PASSWORD_CHANGED, NULL);
        if (view.page && view.page->kind == OPERATION_PAGE_USERTABLE) {
            const UserlogSessionPage *page = &view.page->data.usertable;
            session_display_menu_or_notice(s, DISPLAY_HEADING_ERIKA_K_ACCESS_LOG, NULL);
            u->activity_next = page->next;
            for (unsigned i = 0; i < page->count; i++) {
                const UserlogSessionRow *row = &page->rows[i];
                char login[32], logout[32];
                const DisplayActivityView activity = {.connection = row->connection,
                                                      .transport = row->transport,
                                                      .date = erika_date(row->login_at, login),
                                                      .logout = erika_date(row->logout_at, logout),
                                                      .online = row->logout_at == 0};
                const DisplayListRow display = {.activity = &activity};
                session_display_wrapped_menu(s, DISPLAY_ACTIVITY_TABLE_ROW,
                                             &(DisplayMenuView){.row = &display});
            }
            if (page->next)
                session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_HISTORY_NEXT, NULL);
        }
    }
}
