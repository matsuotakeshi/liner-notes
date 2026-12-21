#define _POSIX_C_SOURCE 200809L
#include "session_wwiv.h"
#include "wwiv_core.h"
#include "editor_core.h"
#include "mmm_input.h"
#include "terminal_pager.h"
#include "session_policy_core.h"
#include "chat.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int wwiv_setting(Session *s, WwivCoreAction action, const char *value, unsigned number) {
    OperationRequest *q = mmm_request(s, BOARD_WWIV);
    if (!q)
        return 0;
    q->action = action;
    q->number = number;
    if (value)
        snprintf(q->title, sizeof(q->title), "%s", value);
    return mmm_submit(s, q, JOB_WWIV_SETTING);
}

void wwiv_enter(Session *s) {
    wwiv_state(s)->restore = 1;
}

void wwiv_tick(Session *s) {
    WwivUi *u = wwiv_state(s);
    if (!s->core.user || s->core.pending || !s->core.active || s->core.closing)
        return;
    if (u->seen_article) {
        if (s->connection.io.drained && !s->connection.io.drained(s->connection.io.context))
            return;
        OperationRequest *q = mmm_request(s, 's');
        if (q) {
            q->board = u->seen_board;
            q->role_board = s->core.board;
            q->number = u->seen_article;
        }
        u->seen_article = u->seen_board = 0;
        if (!q || !mmm_submit(s, q, JOB_WWIV_SEEN))
            mmm_prompt(s);
        return;
    }
    if (!u->restore)
        return;
    u->restore = 0;
    if (!wwiv_setting(s, WWIV_MENU_GET, NULL, 0)) {
        wwiv_menu(s, 0);
        mmm_prompt(s);
    }
}

int wwiv_ready(const Session *s) {
    return !wwiv_secret(s) && wwiv_view(s)->question == WWIV_NO_QUESTION;
}
int wwiv_keep_board(const Session *s) {
    const WwivUi *u = wwiv_view(s);
    return u->scan && (u->common.job == JOB_WWIV_BODY || u->common.job == JOB_POST);
}

void wwiv_refresh(Session *s) {
    WwivUi *u = wwiv_state(s);
    u->dir_count = 0;
    u->board_next = u->title_next = 0;
    u->seen_article = u->seen_board = 0;
    if (u->question == WWIV_PAGE_MORE) {
        OPENSSL_cleanse(u->article_page, sizeof(u->article_page));
        u->page_offset = 0;
        u->question = WWIV_NO_QUESTION;
    }
}

void wwiv_home(Session *s) {
    WwivUi *u = wwiv_state(s);
    u->common.screen = MAIN_SCREEN;
    u->scan = WWIV_IDLE;
    u->question = WWIV_NO_QUESTION;
    u->reading = 0;
    u->pds_batch = 0;
    u->sysop_mail = 0;
    u->common.article = 0;
    wwiv_menu(s, 0);
}

static void location_prompt(Session *s, uint32_t number, const char *name, int pds) {
    char prefix[20], value[81];
    snprintf(prefix, sizeof(prefix), pds ? "(%u)-(" : "[%u][", number);
    unsigned columns = terminal_dimensions(s->connection.columns, s->connection.rows).columns;
    size_t width = columns - strlen(prefix) - 4;
    size_t bytes = terminal_wrap_prefix(name, strlen(name), width);
    memcpy(value, name, bytes);
    value[bytes] = 0;
    const DisplayListRow row = {.id = number, .title = value};
    session_display_menu_or_notice(s, pds ? DISPLAY_VAULT_PROMPT : DISPLAY_MAIN_PROMPT,
                                   &(DisplayMenuView){.row = &row});
}

static void editor_menu(Session *s) {
    const DisplayMenuView view = {.editor_attachments = mmm_view(s)->mail_to != 0};
    session_display_menu_or_notice(s, DISPLAY_EDITOR_HELP, &view);
}

void wwiv_menu(Session *s, int requested) {
    const WwivUi *u = wwiv_view(s);
    const MmmUi *m = &u->common;
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        session_ui_menu_hint(s);
        return;
    }
    if (m->input == INPUT_BODY || m->input == INPUT_EDITOR) {
        editor_menu(s);
        return;
    }
    if (m->screen != MAIL_SCREEN && m->screen != FILER_SCREEN && m->screen != OPEN_SCREEN &&
        m->screen != INDEX_SCREEN && m->screen != NEW_SCREEN && mmm_custom_submenu(s, m->screen))
        return;
    switch (m->screen) {
    case FILER_SCREEN:
        wwiv_pds_menu(s);
        return;
    case OPEN_SCREEN:
    case INDEX_SCREEN:
    case NEW_SCREEN: {
        DisplayMenuView view = {.reading = {.title = m->board_title,
                                            .body = m->screen == OPEN_SCREEN,
                                            .touring = u->scan != WWIV_IDLE,
                                            .all_boards = u->scan == WWIV_SCAN_ALL}};
        DisplayScreen menu = m->screen == NEW_SCREEN     ? DISPLAY_NEWS_MENU
                             : m->screen == INDEX_SCREEN ? DISPLAY_ARTICLE_INDEX_MENU
                                                         : DISPLAY_READER_MENU;
        if (mmm_display_submenu(s, menu, &view))
            return;
        if (menu == DISPLAY_ARTICLE_INDEX_MENU && mmm_display_submenu(s, DISPLAY_BOARD_MENU, &view))
            return;
        if (menu != DISPLAY_READER_MENU && mmm_display_submenu(s, DISPLAY_READER_MENU, &view))
            return;
        session_display_menu_or_notice(s, DISPLAY_READER_MENU, &view);
        return;
    }
    case MAIL_SCREEN:
        if (mmm_display_submenu(s, DISPLAY_MAIL_MENU,
                                &(DisplayMenuView){.mail_sent = u->mail_sent}))
            return;
        session_display_menu_or_notice(s, DISPLAY_MAIL_MENU,
                                       &(DisplayMenuView){.mail_sent = u->mail_sent});
        mmm_extensions_hint(s);
        return;
    case TERM_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_SETTINGS_MENU, NULL);
        return;
    case GAMES_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GAMES_MENU, NULL);
        return;
    case MANAGE_SCREEN:
        mmm_manage_menu(s);
        return;
    case TALK_SCREEN:
        mmm_conference_menu(s);
        return;
    case CHAT_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_CHAT_MENU, NULL);
        return;
    default:
        break;
    }
    if (!requested && u->quiet)
        return;
    session_display_menu_or_notice(s, DISPLAY_MAIN_MENU,
                                   &(DisplayMenuView){.title_emphasis = u->ansi});
    mmm_extensions_hint(s);
    session_ui_menu_hint(s);
    if (s->connection.session_limit_at) {
        uint64_t limit = s->connection.session_limit_at, now = s->core.now;
        unsigned seconds = now < limit ? (unsigned)((limit - now + 999) / 1000) : 0;
        char duration[32];
        snprintf(duration, sizeof(duration), "%02u:%02u:%02u", seconds / 3600, seconds / 60 % 60,
                 seconds % 60);
        const DisplayListRow row = {.title = duration};
        session_display_menu_or_notice(s, DISPLAY_WWIV_TIME_LEFT, &(DisplayMenuView){.row = &row});
    }
}

void wwiv_help(Session *s, const char *topic) {
    (void)topic;
    wwiv_menu(s, 1);
}

static DisplayScreen question_prompt(const WwivUi *u) {
    switch (u->question) {
    case WWIV_SEARCH:
        return DISPLAY_READ_START_PROMPT;
    case WWIV_RECIPIENT:
        return DISPLAY_DIALOG_MAIL_TO;
    case WWIV_WITHDRAW:
    case WWIV_DELETE_MAIL:
    case WWIV_RETRACT_MAIL:
    case WWIV_FILE_DELETE:
        return DISPLAY_DELETE_CONFIRM;
    case WWIV_PROTOCOL:
        return DISPLAY_PROTOCOL_PROMPT;
    case WWIV_FILE_ID:
        return DISPLAY_FILE_ID_PROMPT;
    case WWIV_PAGE_MORE:
        return DISPLAY_READER_MORE;
    case WWIV_FILE_DATE:
        return DISPLAY_DIALOG_NEWS_DATE;
    case WWIV_NO_QUESTION:
        if (u->password == 'o') {
            return DISPLAY_AUTH_PASSWORD_CURRENT;
        }
        if (u->password == 'p') {
            return DISPLAY_AUTH_PASSWORD_NEW;
        }
        if (u->password) {
            return DISPLAY_AUTH_PASSWORD_CONFIRM;
        }
        break;
    }
    return DISPLAY_SCREEN_COUNT;
}

int wwiv_prompt(Session *s) {
    const WwivUi *u = wwiv_view(s);
    const MmmUi *m = &u->common;
    if (u->seen_article) {
        return 1;
    }
    DisplayScreen prompt = DISPLAY_SCREEN_COUNT;
    if (m->input == INPUT_EDITOR) {
        prompt = DISPLAY_EDITOR_PROMPT;
    } else if (m->input == INPUT_BODY) {
        prompt = DISPLAY_EDITOR_BODY_PROMPT;
    } else if (m->input != INPUT_NONE) {
        return 0;
    } else {
        prompt = question_prompt(u);
    }
    if (prompt != DISPLAY_SCREEN_COUNT) {
        session_display_menu_or_notice(s, prompt, NULL);
        return 1;
    }
    switch (m->screen) {
    case FILER_SCREEN:
        if (u->pds_batch) {
            session_display_menu_or_notice(s, DISPLAY_FILE_BATCH_PROMPT, NULL);
        } else {
            location_prompt(s, u->dir_selected, *u->dir_label ? u->dir_label : "/", 1);
        }
        return 1;
    case MAIL_SCREEN:
        session_display_menu_or_notice(
            s, DISPLAY_MAIL_PROMPT,
            &(DisplayMenuView){.mail_reading = u->mail_id && !u->mail_sent,
                               .mail_sent = u->mail_sent});
        return 1;
    case OPEN_SCREEN:
    case INDEX_SCREEN:
    case NEW_SCREEN:
        session_display_menu_or_notice(
            s, DISPLAY_READER_PROMPT,
            &(DisplayMenuView){.reading = {.touring = u->scan != WWIV_IDLE}});
        return 1;
    case MAIN_SCREEN:
    case BOARD_SCREEN:
    case NOTES_SCREEN:
        if (!s->core.user) {
            session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
        } else {
            location_prompt(s, s->core.board, *m->board_title ? m->board_title : "BBS", 0);
        }
        return 1;
    default:
        return 0;
    }
}

static uint32_t read_board(const Session *s) {
    const WwivUi *u = wwiv_view(s);
    return u->scan ? u->reading_board : s->core.board;
}

static void title_page(Session *s, uint32_t cursor) {
    WwivUi *u = wwiv_state(s);
    OperationRequest *q = mmm_request(s, BOARD_WWIV);
    if (!q)
        return;
    q->action = WWIV_TITLES;
    q->board = read_board(s);
    q->role_board = s->core.board;
    q->cursor = cursor;
    strcpy(q->title, u->filter);
    if (mmm_submit(s, q, JOB_WWIV_TITLES))
        u->title_list = 1;
}

static void read_id(Session *s, uint32_t id) {
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = 5;
        q->scope = 1;
        q->board = read_board(s);
        q->role_board = s->core.board;
        q->number = id;
        mmm_submit(s, q, JOB_WWIV_BODY);
    }
}

static void next_message(Session *s, uint32_t cursor) {
    WwivUi *u = wwiv_state(s);
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    q->action = u->scan ? 'n' : 'F';
    q->board = read_board(s);
    q->role_board = s->core.board;
    q->cursor = cursor;
    q->notes_unread = u->scan != WWIV_IDLE;
    if (!mmm_submit(s, q, JOB_WWIV_NEXT) && u->scan)
        wwiv_home(s);
}

static void request_scan_boards(Session *s, uint32_t cursor) {
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'B';
        q->scope = 1;
        q->cursor = cursor;
        mmm_submit(s, q, JOB_WWIV_SCAN_BOARDS);
    }
}

static void scan_next_board(Session *s) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    m->article = 0;
    u->filter[0] = 0;
    u->cursor = u->title_next = 0;
    if (u->scan_index < u->scan_count) {
        u->reading_board = u->scan_boards[u->scan_index++];
        next_message(s, 0);
    } else if (!u->scan_custom && u->scan_page_next) {
        request_scan_boards(s, u->scan_page_next);
    } else {
        if (!session_display_emit(s, DISPLAY_NEWS_COMPLETE)) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_WWIV_NEWS_COMPLETE, NULL);
        }
        wwiv_home(s);
    }
}

static void scan(Session *s, WwivScan scope) {
    WwivUi *u = wwiv_state(s);
    u->scan = scope;
    u->common.screen = NEW_SCREEN;
    u->common.article = 0;
    u->cursor = u->title_next = 0;
    u->filter[0] = 0;
    if (scope == WWIV_SCAN_BOARD) {
        u->reading_board = s->core.board;
        next_message(s, 0);
        return;
    }
    u->scan_count = u->scan_index = 0;
    u->scan_page_next = UINT32_MAX;
    u->scan_custom = 0;
    if (wwiv_setting(s, WWIV_SCANLIST_GET, NULL, 0))
        u->scan_selected = 1;
    else
        wwiv_home(s);
}

static void post(Session *s, uint32_t parent) {
    MmmUi *m = mmm_state(s);
    OperationRequest *q = mmm_request(s, 'e');
    if (!q)
        return;
    q->number = parent;
    q->board = read_board(s);
    q->role_board = s->core.board;
    uint32_t board = q->board;
    if (mmm_submit(s, q, JOB_PREPARE)) {
        m->post_parent = parent;
        m->note_board = board;
    }
}

static void reading_line(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    uint32_t id;
    if (wwiv_key(c, "Q") && !*c.argument)
        wwiv_home(s);
    else if (wwiv_key(c, "B") && !*c.argument && u->scan == WWIV_SCAN_ALL)
        scan_next_board(s);
    else if (wwiv_key(c, "") && (u->scan || m->article || u->reading))
        next_message(s, u->cursor);
    else if (wwiv_key(c, "") && u->title_list && u->title_next)
        title_page(s, u->title_next);
    else if (wwiv_key(c, "T") && !*c.argument) {
        u->filter[0] = 0;
        title_page(s, 0);
    } else if (wwiv_key(c, "MORE") && !*c.argument && u->title_next)
        title_page(s, u->title_next);
    else if (!*c.argument && mmm_number(c.key, &id))
        read_id(s, id);
    else if (wwiv_key(c, "R") && m->article && !*c.argument)
        read_id(s, m->article);
    else if (wwiv_key(c, "A") && m->article && !*c.argument && board_feature_enabled("mail") &&
             *u->author)
        mmm_ui_mail_command(s, "send", u->author);
    else if (wwiv_key(c, "P") && !*c.argument)
        post(s, 0);
    else if (wwiv_key(c, "REPLY") && m->article && !*c.argument)
        post(s, m->article);
    else if (wwiv_key(c, "?"))
        wwiv_menu(s, 1);
    else
        mmm_bad_service_command(s);
}

static void await_body_output(Session *s) {
    if (!s->core.active || s->core.closing || !s->core.user)
        return;
    WwivUi *u = wwiv_state(s);
    u->seen_article = u->common.article;
    u->seen_board = read_board(s);
}

static void page_body(Session *s) {
    WwivUi *u = wwiv_state(s);
    char out[CONTENT_BODY + 3];
    int more = terminal_pager_render(u->article_page, &u->page_offset, s->connection.columns,
                                     s->connection.rows, out, sizeof(out));
    session_impl_queue_text(s, out);
    if (more > 0)
        u->question = WWIV_PAGE_MORE;
    else {
        u->question = WWIV_NO_QUESTION;
        u->page_offset = 0;
        OPENSSL_cleanse(u->article_page, sizeof(u->article_page));
        await_body_output(s);
    }
    OPENSSL_cleanse(out, sizeof(out));
}

static void mail_send(Session *s, char *name) {
    WwivUi *u = wwiv_state(s);
    if (!*name)
        u->question = WWIV_RECIPIENT;
    else if (!mmm_ui_mail_command(s, "send", name))
        mmm_bad_service_command(s);
}

static void mail_line(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    uint32_t id;
    if (wwiv_key(c, "Q"))
        wwiv_home(s);
    else if (wwiv_key(c, "?"))
        wwiv_menu(s, 1);
    else if (wwiv_key(c, "L"))
        mmm_mail_list(s, u->mail_sent ? MAIL_LIST_SENT : MAIL_LIST_INBOX, 0);
    else if (wwiv_key(c, "MORE") && mmm_ui_mail_command(s, "more", c.argument))
        return;
    else if (wwiv_key(c, "K") && u->mail_sent && mmm_number(c.argument, &id)) {
        u->target_id = id;
        u->question = WWIV_RETRACT_MAIL;
    } else if (wwiv_key(c, "D") && !u->mail_sent && u->mail_id && !*c.argument) {
        u->target_id = u->mail_id;
        u->question = WWIV_DELETE_MAIL;
    } else if (wwiv_key(c, "I") && !u->mail_sent)
        mmm_ui_mail_command(s, "next", c.argument);
    else if (wwiv_key(c, "R") && u->mail_id)
        mmm_simple_operation(s, 'm', 'R', u->mail_id, JOB_MAIL);
    else if (wwiv_key(c, "A") && !u->mail_sent && u->mail_id)
        mmm_simple_operation(s, 'm', 'Q', u->mail_id, JOB_MAIL);
    else if (wwiv_key(c, "E"))
        mail_send(s, c.argument);
    else if (!*c.argument && mmm_number(c.key, &id))
        mmm_simple_operation(s, 'm', 'R', id, JOB_MAIL);
    else
        mmm_bad_service_command(s);
}

static void scan_settings(Session *s, char *arg) {
    WwivCommand c = wwiv_command(arg);
    if (wwiv_key(c, "")) {
        wwiv_setting(s, WWIV_SCANLIST_GET, NULL, 0);
        return;
    }
    int reset = wwiv_key(c, "RESET") && !*c.argument;
    MmmScanTargets targets = {0};
    if (!reset &&
        (!wwiv_key(c, "SET") || !mmm_scanlist_parse(c.argument, &targets) || !targets.count)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_WWIV);
    if (q) {
        q->action = WWIV_SCANLIST_SAVE;
        q->mmm_scanlist = targets;
        mmm_submit(s, q, JOB_WWIV_SETTING);
    }
}

static void search(Session *s, const char *text) {
    WwivUi *u = wwiv_state(s);
    uint32_t id;
    if (mmm_number(text, &id)) {
        u->reading = 1;
        read_id(s, id);
    } else if (!*text || mmm_ui_text_valid(text, 80)) {
        strcpy(u->filter, text);
        title_page(s, 0);
    } else
        mmm_bad_service_command(s);
}

int wwiv_secret(const Session *s) {
    return wwiv_view(s)->password != 0;
}

void wwiv_password(Session *s, char *line) {
    WwivUi *u = wwiv_state(s);
    size_t n = strlen(line);
    PasswordAction action =
        password_flow_action(u->password, 1, !strcmp(line, "/CANCEL"), n,
                             !strcmp(line, u->old_password), !strcmp(line, u->new_password));
    if (action == PASSWORD_STORE_OLD) {
        memcpy(u->old_password, line, n + 1);
        u->password = 'p';
    } else if (action == PASSWORD_STORE_NEW) {
        memcpy(u->new_password, line, n + 1);
        u->password = 'c';
    } else {
        if (action == PASSWORD_CHANGE) {
            OperationRequest *q = mmm_request(s, 'k');
            if (q) {
                strcpy(q->password, u->old_password);
                strcpy(q->new_password, u->new_password);
                mmm_submit(s, q, JOB_WWIV_ACTIVITY);
            }
        } else if (action != PASSWORD_CANCEL)
            mmm_bad_service_command(s);
        u->password = 0;
        OPENSSL_cleanse(u->old_password, sizeof(u->old_password));
        OPENSSL_cleanse(u->new_password, sizeof(u->new_password));
    }
    OPENSSL_cleanse(line, n);
}

static int board_command(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    uint32_t id;
    if (wwiv_key(c, "?")) {
        wwiv_menu(s, 1);
    } else if (wwiv_key(c, "*") && !*c.argument) {
        m->parent = 0;
        mmm_ui_boards(s, 0);
    } else if (wwiv_key(c, "MORE") && !*c.argument && u->board_next) {
        mmm_ui_boards(s, u->board_next);
    } else if ((wwiv_key(c, "GO") && *c.argument) || (!*c.argument && mmm_number(c.key, &id))) {
        mmm_ui_enter_board(s, wwiv_key(c, "GO") ? c.argument : c.key, OPEN_BOARD_MENU);
    } else if (wwiv_key(c, "T") && !*c.argument && board_feature_enabled("vault")) {
        m->screen = FILER_SCREEN;
        m->service_next = 0;
        u->file_next_is_dirs = 0;
        wwiv_pds_menu(s);
    } else if (wwiv_key(c, "N") && !*c.argument) {
        scan(s, WWIV_SCAN_ALL);
    } else if (wwiv_key(c, "Q") && !*c.argument) {
        scan(s, WWIV_SCAN_BOARD);
    } else if (wwiv_key(c, "S") || wwiv_key(c, "ST")) {
        u->reading = u->title_list = 0;
        m->screen = INDEX_SCREEN;
        m->article = 0;
        u->cursor = u->title_next = 0;
        if (wwiv_key(c, "S") && !*c.argument) {
            u->question = WWIV_SEARCH;
        } else {
            search(s, c.argument);
        }
    } else if (wwiv_key(c, "P") && !*c.argument) {
        post(s, 0);
    } else if (wwiv_key(c, "R") && mmm_number(c.argument, &id)) {
        u->target_id = id;
        u->question = WWIV_WITHDRAW;
    } else {
        return 0;
    }
    return 1;
}

static void open_mail(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    uint32_t id;
    m->screen = MAIL_SCREEN;
    u->mail_sent = wwiv_key(c, "K");
    u->mail_id = 0;
    m->service_next = 0;
    if (wwiv_key(c, "E")) {
        mail_send(s, c.argument);
    } else if (wwiv_key(c, "F") && !*c.argument) {
        mmm_clear_composition(m);
        u->sysop_mail = 1;
        m->input = INPUT_TITLE;
    } else if (wwiv_key(c, "M") && mmm_number(c.argument, &id)) {
        mmm_simple_operation(s, 'm', 'R', id, JOB_MAIL);
    } else {
        mmm_mail_list(s, u->mail_sent ? MAIL_LIST_SENT : MAIL_LIST_INBOX, 0);
    }
}

static void main_line(Session *s, WwivCommand c, char *line) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    if (board_command(s, c)) {
        return;
    }
    if (wwiv_key(c, "X") && !*c.argument) {
        wwiv_setting(s, WWIV_MENU_SET, NULL, (unsigned)(!u->quiet + 2 * u->ansi));
    } else if ((wwiv_key(c, "D") || wwiv_key(c, "Y")) && !*c.argument) {
        mmm_ui_open_setup(s);
    } else if (wwiv_key(c, "$") && !*c.argument) {
        u->password = 'o';
    } else if (wwiv_key(c, "I") && !*c.argument) {
        session_display_menu_or_notice(
            s, DISPLAY_RUNTIME_VERSION,
            &(DisplayMenuView){.row = &(DisplayListRow){.title = LINER_VERSION_TEXT}});
        mmm_settings_summary(s);
    } else if (wwiv_key(c, "U")) {
        if (*c.argument) {
            mmm_profile(s, c.argument);
        } else {
            m->profile_scope = 0;
            m->profile_filter[0] = 0;
            mmm_ui_profile_search(s, 0);
        }
    } else if (wwiv_key(c, "USERS") && !*c.argument && m->profile_next) {
        mmm_ui_profile_search(s, m->profile_next);
    } else if (wwiv_key(c, "C") && board_feature_enabled("chat")) {
        mmm_sysop_call(s, c.argument);
    } else if (wwiv_key(c, "L") && (!*c.argument || (!strcmp(c.argument, "+") && u->log_next))) {
        OperationRequest *q = mmm_request(s, '!');
        if (q) {
            q->action = 'u';
            q->notes_unread = s->core.admin;
            q->cursor = *c.argument ? u->log_next : 0;
            mmm_submit(s, q, JOB_WWIV_ACTIVITY);
        }
    } else if (wwiv_key(c, "CHAT") && !*c.argument && board_feature_enabled("chat")) {
        mmm_chat_request(s, 'J', 0, "");
    } else if (wwiv_key(c, ".") && !*c.argument) {
        mmm_games(s, 0);
    } else if (wwiv_key(c, "O") && !*c.argument) {
        mmm_off(s, 1);
    } else if (wwiv_key(c, "DRAFT")) {
        mmm_ui_note_draft_command(s, c.argument);
    } else if (wwiv_key(c, "UI")) {
        mmm_ui_choose_profile(s, c.argument);
    } else if (wwiv_key(c, "LOGOUT") || wwiv_key(c, "TALK")) {
        mmm_ui_shared_command(s, line);
    } else if (wwiv_key(c, "TOPIC") && session_topic_command(s, line)) {
        return;
    } else if (board_feature_enabled("mail") &&
               (wwiv_key(c, "M") || wwiv_key(c, "K") || wwiv_key(c, "E") || wwiv_key(c, "F"))) {
        open_mail(s, c);
    } else {
        mmm_bad_service_command(s);
    }
}

static void answer_question(Session *s, WwivCommand c, char *line) {
    WwivUi *u = wwiv_state(s);
    if (u->question == WWIV_PAGE_MORE) {
        if (wwiv_key(c, "")) {
            page_body(s);
        } else if (wwiv_key(c, "Q")) {
            wwiv_refresh(s);
            wwiv_home(s);
        }
        return;
    }
    if (wwiv_pds_question(s, c, line)) {
        return;
    }
    WwivQuestion question = u->question;
    u->question = WWIV_NO_QUESTION;
    if (question == WWIV_SEARCH) {
        if (wwiv_key(c, "Q") && !*c.argument) {
            wwiv_home(s);
        } else {
            search(s, line);
        }
        return;
    }
    if (question == WWIV_RECIPIENT) {
        if (!wwiv_key(c, "/CANCEL") && !wwiv_key(c, "")) {
            mail_send(s, line);
        }
        return;
    }
    if (!wwiv_key(c, "Y") || *c.argument) {
        return;
    }
    if (question == WWIV_WITHDRAW) {
        OperationRequest *q = mmm_request(s, 'Z');
        if (q) {
            q->action = 1;
            q->number = u->target_id;
            q->cursor = 1;
            mmm_submit(s, q, JOB_NOTE_CHANGE);
        }
    } else {
        mmm_simple_operation(s, 'm', question == WWIV_DELETE_MAIL ? 'D' : 'K', u->target_id,
                             JOB_MAIL);
    }
}

static int terminal_command(Session *s, WwivCommand c) {
    if (wwiv_key(c, "SCANSET")) {
        scan_settings(s, c.argument);
        return 1;
    }
    if (!wwiv_key(c, "PAGER") && !wwiv_key(c, "ANSI")) {
        return 0;
    }
    WwivCommand toggle = wwiv_command(c.argument);
    WwivUi *u = wwiv_state(s);
    if (*toggle.argument || (!wwiv_key(toggle, "ON") && !wwiv_key(toggle, "OFF"))) {
        mmm_bad_service_command(s);
    } else if (wwiv_key(c, "PAGER")) {
        u->common.pager = wwiv_key(toggle, "ON");
        mmm_settings_summary(s);
    } else {
        wwiv_setting(s, WWIV_MENU_SET, NULL, (unsigned)(u->quiet + 2 * wwiv_key(toggle, "ON")));
    }
    return 1;
}

void wwiv_line(Session *s, char *line) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    WwivCommand c = wwiv_command(line);
    if (!s->core.user) {
        if (wwiv_key(c, "O")) {
            mmm_off(s, 1);
        } else {
            mmm_ui_shared_command(s, line);
        }
        return;
    }
    if (u->question != WWIV_NO_QUESTION) {
        answer_question(s, c, line);
        return;
    }
    switch (m->screen) {
    case MAIN_SCREEN:
    case BOARD_SCREEN:
    case NOTES_SCREEN:
        main_line(s, c, line);
        break;
    case INDEX_SCREEN:
    case OPEN_SCREEN:
    case NEW_SCREEN:
        reading_line(s, c);
        break;
    case MAIL_SCREEN:
        mail_line(s, c);
        break;
    case FILER_SCREEN:
        wwiv_pds_line(s, c);
        break;
    case TERM_SCREEN:
        if (terminal_command(s, c)) {
            break;
        }
        /* fall through */
    case GAMES_SCREEN:
    case MANAGE_SCREEN:
    case TALK_SCREEN:
    case CHAT_SCREEN:
        if (wwiv_key(c, "Q") && m->screen != CHAT_SCREEN && m->screen != TALK_SCREEN) {
            wwiv_home(s);
        } else {
            mmm_ui_shared_command(s, line);
        }
        break;
    default:
        wwiv_home(s);
        break;
    }
}

int wwiv_sysop_editor_send(Session *s) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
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
            mmm_submit(s, q, JOB_WWIV_SYSOP_MAIL);
        }
    }
    return 1;
}

int wwiv_editor(Session *s, char *text) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    if (m->input == INPUT_TITLE)
        return 0;
    WwivCommand c = wwiv_command(text);
    EditorDocument doc = {m->title, m->body, m->undo_title, m->undo_body, &m->undo};
    EditorInfo info;
    char edit[3] = {0};
    if (wwiv_key(c, "/HELP") || (m->input == INPUT_EDITOR && wwiv_key(c, "?")))
        editor_menu(s);
    else if (wwiv_key(c, "/EX") && !*c.argument) {
        m->input = INPUT_EDITOR;
        editor_menu(s);
    } else if (wwiv_key(c, "/ES") && !*c.argument)
        edit[0] = 'w';
    else if (wwiv_key(c, "/ABT") && !*c.argument) {
        edit[0] = 'q';
        u->sysop_mail = 0;
    } else if (wwiv_key(c, "/LI") && !*c.argument)
        edit[0] = 'l';
    else if (wwiv_key(c, "/ADD") && !*c.argument)
        edit[0] = 'u';
    else if (wwiv_key(c, "/DRAFT") && !*c.argument && !u->sysop_mail)
        edit[0] = 's';
    else if (wwiv_key(c, "/CLR") && !*c.argument) {
        if (editor_apply(&doc, EDITOR_CLEAR, 0, 0, NULL) != EDITOR_OK)
            mmm_bad_service_command(s);
        m->insert_at = 1;
    } else if (wwiv_key(c, "/RL")) {
        if (editor_inspect(&doc, &info) != EDITOR_OK || !info.lines ||
            editor_apply(&doc, EDITOR_REPLACE, info.lines, info.lines, c.argument) != EDITOR_OK)
            mmm_bad_service_command(s);
    } else if ((text[0] == '/') && (text[1] == 'S' || text[1] == 's') &&
               (text[2] == 'U' || text[2] == 'u') && text[3] == '/') {
        char *before = text + 4, *after = strchr(before, '/');
        char *end = after ? strchr(after + 1, '/') : NULL;
        if (!end || end[1] || after == before || editor_inspect(&doc, &info) != EDITOR_OK ||
            !info.lines)
            mmm_bad_service_command(s);
        else {
            *after++ = 0;
            *end = 0;
            if (editor_transform(&doc, info.lines, info.lines, 0, before, after) != EDITOR_OK)
                mmm_bad_service_command(s);
        }
    } else {
        if (u->sysop_mail && m->input == INPUT_EDITOR && !strcmp(text, "q"))
            u->sysop_mail = 0;
        return 0;
    }
    if (*edit) {
        MmmPrompt before = m->input;
        m->input = INPUT_EDITOR;
        mmm_ui_editor(s, edit);
        if (before == INPUT_BODY && !s->core.pending && (*edit == 's' || *edit == 'l'))
            m->input = INPUT_BODY;
    }
    return 1;
}

void wwiv_board(Session *s) {
    WwivUi *u = wwiv_state(s);
    u->common.screen = MAIN_SCREEN;
    u->board_next = 0;
    u->reading = 0;
    if (u->all_pending) {
        u->all_pending = 0;
        wwiv_menu(s, 0);
    } else if (*u->common.board_title)
        session_menu_wrap(s, u->common.board_title);
}

static void board_page(Session *s, const ArticleBoardsPage *p) {
    WwivUi *u = wwiv_state(s);
    u->common.screen = MAIN_SCREEN;
    u->board_next = p->next;
    if (!session_display_emit_boards(s, p, 0, 0))
        session_display_unavailable(s);
}

static void titles_result(Session *s, const ArticlePage *p) {
    WwivUi *u = wwiv_state(s);
    u->title_next = p->next;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < p->count; i++) {
        const ArticleSummary *article = &p->rows[i];
        rows[i] = (DisplayListRow){.article = article,
                                   .author = article->author,
                                   .unread = (p->unread_mask & (1u << i)) != 0,
                                   .own = !strcmp(article->author, s->core.username)};
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, (DisplayListView){.next = p->next},
                                   rows, p->count))
        session_display_unavailable(s);
}

static int calendar_time(time_t at, struct tm *out) {
#ifdef _WIN32
    return localtime_s(out, &at) == 0;
#else
    return localtime_r(&at, out) != NULL;
#endif
}

static void today_history(Session *s, const UserlogSessionPage *p) {
    WwivUi *u = wwiv_state(s);
    time_t now = time(NULL);
    struct tm today;
    if (!calendar_time(now, &today))
        return;
    session_display_menu_or_notice(s, DISPLAY_HEADING_WWIV_WWIV_TODAY_S_CONNECTIONS, NULL);
    u->log_next = p->next;
    for (unsigned i = 0; i < p->count; i++) {
        const UserlogSessionRow *item = &p->rows[i];
        time_t stamp = (time_t)item->login_at;
        struct tm login;
        if (!calendar_time(stamp, &login))
            continue;
        if (login.tm_year != today.tm_year || login.tm_yday != today.tm_yday) {
            u->log_next = 0;
            break;
        }
        char when[12];
        if (!strftime(when, sizeof(when), "%H:%M:%S", &login))
            continue;
        const DisplayActivityView activity = {.date = when,
                                              .member = item->user,
                                              .transport = item->transport,
                                              .seconds = item->seconds};
        const DisplayListRow row = {.activity = &activity};
        session_display_wrapped_menu(s, DISPLAY_ACTIVITY_TABLE_ROW,
                                     &(DisplayMenuView){.row = &row});
    }
    if (u->log_next)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_HISTORY_MORE, NULL);
}

static void scan_targets(Session *s, const MmmScanList *list) {
    WwivUi *u = wwiv_state(s);
    if (u->scan_selected) {
        u->scan_selected = 0;
        u->scan_custom = list->custom;
        for (unsigned i = 0; i < list->count; i++) {
            u->scan_boards[u->scan_count++] = list->rows[i].board;
        }
        if (u->scan_custom) {
            scan_next_board(s);
        } else {
            request_scan_boards(s, 0);
        }
        return;
    }
    if (!list->custom) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_SCAN_ALL, NULL);
        return;
    }
    for (unsigned i = 0; i < list->count; i++) {
        const DisplayListRow row = {.id = list->rows[i].board, .title = list->rows[i].title};
        char text[DISPLAY_OUTPUT_MAX];
        if (session_display_render_menu(s, DISPLAY_SCAN_BOARD_TARGET,
                                        &(DisplayMenuView){.row = &row}, 1, text, sizeof(text))) {
            session_menu_wrap(s, text);
        } else {
            session_display_unavailable(s);
        }
    }
}

static void menu_result(Session *s, const OperationResult *r) {
    WwivUi *u = wwiv_state(s);
    u->quiet = (r->since & 1) != 0;
    u->ansi = (r->since & 2) != 0;
    if (r->service_action == WWIV_MENU_GET) {
        u->all_pending = 1;
        mmm_ui_enter_board(s, "", OPEN_BOARD_MENU);
        if (!s->core.pending) {
            u->all_pending = 0;
            wwiv_menu(s, 0);
        }
    } else if (u->common.screen == TERM_SCREEN) {
        session_display_menu_or_notice(
            s, u->ansi ? DISPLAY_GUIDE_WWIV_ANSI_ON : DISPLAY_GUIDE_WWIV_ANSI_OFF, NULL);
    } else if (u->quiet) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_MENUS_HIDDEN, NULL);
    } else {
        wwiv_menu(s, 1);
    }
}

static void setting_result(Session *s, const OperationResult *r, const OperationPage *p) {
    switch (r->service_action) {
    case WWIV_MENU_GET:
    case WWIV_MENU_SET:
        menu_result(s, r);
        break;
    case WWIV_SCANLIST_GET:
        if (p && p->kind == OPERATION_PAGE_MMM_SCANLIST) {
            scan_targets(s, &p->data.mmm_scanlist);
        }
        break;
    case WWIV_SCANLIST_SAVE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_SCAN_SAVED, NULL);
        break;
    case WWIV_FILE_DATE_GET:
    case WWIV_FILE_DATE_SET:
        wwiv_pds_result(s, JOB_WWIV_SETTING, r, (SessionResultView){0});
        break;
    }
}

static void failed_job(Session *s, MmmJob job) {
    WwivUi *u = wwiv_state(s);
    switch (job) {
    case JOB_TRANSFER:
        u->disconnect_after = 0;
        break;
    case JOB_BOARD:
        u->all_pending = 0;
        break;
    case JOB_FILES:
    case JOB_FILE_ADD:
        u->question = WWIV_NO_QUESTION;
        break;
    case JOB_WWIV_SETTING:
        u->scan_selected = 0;
        if (u->scan) {
            wwiv_home(s);
        }
        break;
    case JOB_WWIV_SCAN_BOARDS:
        wwiv_home(s);
        break;
    case JOB_WWIV_BODY:
    case JOB_WWIV_NEXT:
    case JOB_WWIV_SEEN:
        if (u->scan == WWIV_SCAN_ALL) {
            scan_next_board(s);
        } else if (u->scan) {
            wwiv_home(s);
        }
        break;
    default:
        break;
    }
}

static void next_result(Session *s, const ArticlePage *page) {
    const WwivUi *u = wwiv_view(s);
    if (page->count) {
        read_id(s, page->rows[0].id);
    } else if (page->next) {
        next_message(s, page->next);
    } else if (u->scan == WWIV_SCAN_ALL) {
        scan_next_board(s);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_READ_END, NULL);
        if (u->scan) {
            wwiv_home(s);
        }
    }
}

static void body_result(Session *s, SessionResultView result) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    const OperationContent *c = result.content;
    if (!c || c->state != ARTICLE_VISIBLE || !result.body) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MESSAGE_UNAVAILABLE, NULL);
        return;
    }
    const DisplayListRow row = {.id = c->id, .author = c->author, .title = c->title};
    session_display_wrapped_menu(
        s, DISPLAY_ARTICLE_BODY_HEADER,
        &(DisplayMenuView){.row = &row, .reading = {.scope_board = read_board(s)}});
    m->article = c->id;
    u->cursor = c->id + 1;
    u->reading = 1;
    u->title_list = 0;
    strcpy(u->author, c->author);
    if (!u->scan) {
        m->screen = OPEN_SCREEN;
    }
    if (m->pager && c->size <= CONTENT_BODY) {
        snprintf(u->article_page, sizeof(u->article_page), "%s\r\n", result.body);
        u->page_offset = 0;
        page_body(s);
    } else {
        session_impl_queue_text(s, result.body);
        session_impl_queue_text(s, "\r\n");
        await_body_output(s);
    }
}

void wwiv_result(Session *s, MmmJob job, const OperationResult *r, SessionResultView result) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    const OperationPage *p = result.page;
    const OperationContent *c = result.content;
    if (result.status != SESSION_RESULT_OK) {
        failed_job(s, job);
        return;
    }
    switch (job) {
    case JOB_BOARDS:
        if (p && p->kind == OPERATION_PAGE_BOARDS) {
            board_page(s, &p->data.boards);
        }
        break;
    case JOB_WWIV_SETTING:
        setting_result(s, r, p);
        break;
    case JOB_WWIV_SCAN_BOARDS:
        if (p && p->kind == OPERATION_PAGE_BOARDS) {
            const ArticleBoardsPage *list = &p->data.boards;
            u->scan_count = u->scan_index = 0;
            u->scan_page_next = list->next;
            for (unsigned i = 0; i < list->count; i++) {
                u->scan_boards[u->scan_count++] = list->rows[i].id;
            }
            scan_next_board(s);
        }
        break;
    case JOB_WWIV_TITLES:
        if (p && p->kind == OPERATION_PAGE_ARTICLES) {
            titles_result(s, &p->data.articles);
        }
        break;
    case JOB_WWIV_NEXT:
        if (p && p->kind == OPERATION_PAGE_ARTICLES) {
            next_result(s, &p->data.articles);
        }
        break;
    case JOB_WWIV_BODY:
        body_result(s, result);
        break;
    case JOB_MAIL:
        if (c && c->kind == 2) {
            u->mail_id = c->id;
        } else if (r->mail_action == 'D' || r->mail_action == 'K' ||
                   (p && p->kind == OPERATION_PAGE_MAIL)) {
            u->mail_id = 0;
        }
        break;
    case JOB_WWIV_SYSOP_MAIL:
        u->sysop_mail = 0;
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SYSOP_MAIL_SENT, NULL);
        break;
    case JOB_WWIV_ACTIVITY:
        if (r->password_changed) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_PASSWORD_CHANGED, NULL);
        }
        if (p && p->kind == OPERATION_PAGE_USERTABLE) {
            today_history(s, &p->data.usertable);
        }
        break;
    default:
        break;
    }
}
