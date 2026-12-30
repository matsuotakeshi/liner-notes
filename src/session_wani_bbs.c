#define _POSIX_C_SOURCE 200809L
#include "session_wani_bbs.h"
#include "utf8_scalar.h"
#include "mmm_input.h"
#include "date_filter.h"
#include "editor_core.h"
#include "session_policy_core.h"
#include "vault_commands.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int wani_secret(const Session *s) {
    return wani_view(s)->password_step != 0;
}
int wani_ready(const Session *s) {
    return !wani_view(s)->password_step && !wani_view(s)->topic_step;
}

void wani_refresh(Session *s) {
    wani(s)->row_count = 0;
}

int wani_request(Session *s, int action, uint32_t number, int scope, MmmJob job) {
    OperationRequest *q = mmm_scoped_request(s, BOARD_WANI, action, number, scope);
    return mmm_submit(s, q, job);
}

static void board_name(Session *s, const char *target, uint32_t parent) {
    uint32_t id;
    if (mmm_board_number(target, &id)) {
        mmm_ui_board_menu(s, id);
        return;
    }
    OperationRequest *q = mmm_board_lookup_request(s, target, MMM_WANI_DIRECTORY, parent);
    mmm_submit(s, q, JOB_WANI_RESOLVE);
}

static void home(Session *s) {
    WaniUi *u = wani(s);
    u->common.screen = MAIN_SCREEN;
    u->common.parent = u->common.depth = u->common.row_count = u->common.next = 0;
    u->view = WANI_HOME_BOARD;
    u->traversal = 0;
    u->opening = 0;
}

/* Both a displayed article and a mail result select the current author.
 * Only the article changes the root and suggested reply title. */
static void remember_content(WaniUi *u, const OperationContent *entry) {
    u->article = entry->id;
    u->parent = entry->parent;
    memcpy(u->author, entry->author, sizeof(u->author));
}

void wani_render_article(Session *s, const OperationContent *entry) {
    WaniUi *u = wani(s);
    u->view = WANI_ARTICLE;
    u->root = entry->root;
    remember_content(u, entry);
    if (!strncmp(entry->title, "Re: ", 4)) {
        strcpy(u->reply_title, entry->title);
    } else {
        size_t length = utf8_prefix_bytes(entry->title, strlen(entry->title), 76);
        snprintf(u->reply_title, sizeof(u->reply_title), "Re: %.*s", (int)length, entry->title);
    }
    wani_article_header(s, entry);
}

void wani_save_personal(Session *s, uint32_t id, int mail) {
    if (!id) {
        mmm_bad_service_command(s);
        return;
    }
    if (mail) {
        mmm_simple_operation(s, 'm', 'R', id, JOB_WANI_PERSONAL);
    } else {
        mmm_read_board_article(s, id, 0, JOB_WANI_PERSONAL);
    }
}

void wani_result(Session *s, MmmJob job, const OperationResult *r, SessionResultView result) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const OperationPage *page = result.page;
    if (job == JOB_WANI_MODE) {
        wani_reader_mode(s, r->service_number);
    } else if (job == JOB_WANI_PAGE && page && page->kind == OPERATION_PAGE_ARTICLES) {
        wani_reader_page(s, &page->data.articles);
    } else if (job == JOB_WANI_RESOLVE && r->service_number) {
        mmm_ui_board_menu(s, r->service_number);
    } else if (job == JOB_WANI_WINDOW) {
        wani_reader_window(s, r->since, r->until);
    } else if (job == JOB_WANI_SCAN && page && page->kind == OPERATION_PAGE_MMM_SCANLIST) {
        wani_reader_scan(s, &page->data.mmm_scanlist);
    } else if (job == JOB_WANI_CONFIG) {
        session_display_menu_or_notice(s, DISPLAY_WANI_SETTING_SAVED, NULL);
        if (r->service_action == WANI_VIEW_SET && m->screen == BOARD_SCREEN) {
            wani_board_enter(s);
        }

    } else if (job == JOB_WANI_PERSONAL && result.content &&
               (result.content->kind == 2 || result.content->state == ARTICLE_VISIBLE)) {
        wani_store_personal(s, result.body, result.content->size);
    } else if (job == JOB_WANI_PASSWORD) {
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CHANGED, NULL);
    } else if (job == JOB_WANI_SIGNATURE && m->input == INPUT_EDITOR) {
        EditorDocument d = mmm_editor_document(m);
        if (!*r->draft_body ||
            editor_apply(&d, EDITOR_APPEND_BLOCK, 0, 0, r->draft_body) != EDITOR_OK) {
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_INSERT_FAILED, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_INSERTED, NULL);
        }
    } else if (job == JOB_WANI_TOPIC && page && page->kind == OPERATION_PAGE_CONFERENCE) {
        wani_topic_result(s, &page->data.conference);
    } else if (job == JOB_MAIL && result.content && result.content->kind == 2) {
        remember_content(u, result.content);
    }
}

static void password_input(Session *s, char *line) {
    WaniUi *u = wani(s);
    const int mode = u->password_step == 1 ? 'o' : u->password_step == 2 ? 'p' : 'c';
    const MmmPasswordStep step = {.mode = mode,
                                  .cancel = !strcmp(line, "/CANCEL"),
                                  .job = JOB_WANI_PASSWORD,
                                  .failure = DISPLAY_AUTH_PASSWORD_CHANGE_FAILED,
                                  .new_prompt = 2,
                                  .confirm_prompt = 3,
                                  .done_prompt = 0};
    u->password_step = mmm_password_step(s, &u->change, line, step);
}

void wani_open_mail(Session *s, char *recipient) {
    WaniUi *u = wani(s);
    u->common.screen = MAIL_SCREEN;
    u->article = u->parent = 0;
    if (!*recipient) {
        mmm_mail_list(s, MAIL_LIST_INBOX, 0);
    } else if (!mmm_mail_begin(s, recipient)) {
        mmm_bad_service_command(s);
    }
}

/* Parent navigation depends on the current screen. A nested board
 * listing follows its own stack before falling back to the home screen. */
static void parent_directory(Session *s) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (m->screen == NOTES_SCREEN && mmm_pop_board_parent(m)) {
        mmm_ui_boards(s, 0);
    } else if (m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN ||
               m->screen == OPEN_SCREEN) {
        u->view = WANI_HOME_BOARD;
        u->traversal = 0;
        mmm_ui_boards(s, 0);
    } else if (m->screen == MAIL_SCREEN || m->screen == MANAGE_SCREEN) {
        mmm_ui_open_setup(s);
    } else {
        home(s);
    }
}

static void enter_pool(Session *s, const char *path) {
    wani(s)->common.screen = FILER_SCREEN;
    mmm_file_enter(s, path);
}

static int navigate(Session *s, const char *path) {
    if (!*path || !strcmp(path, "/")) {
        home(s);
        return 1;
    }
    if (!strcmp(path, "..")) {
        parent_directory(s);
        return 1;
    }
    if (*path == '/') {
        path++;
    }
    if (wani_equal(path, "board")) {
        mmm_ui_root_boards(s);
        return 1;
    }
    if (!strncmp(path, "board/", 6) && !strchr(path + 6, '/')) {
        board_name(s, path + 6, 0);
        return 1;
    }
    if (wani_equal(path, "pool") || !strncmp(path, "pool/", 5)) {
        enter_pool(s, path[4] ? path + 5 : "");
        return 1;
    }
    if (wani_equal(path, "system")) {
        mmm_ui_open_setup(s);
        return 1;
    }
    if (wani_equal(path, "system/mail")) {
        char inbox[] = "";
        wani_open_mail(s, inbox);
        return 1;
    }
    if (wani_equal(path, "game")) {
        mmm_games(s, 0);
        return 1;
    }
    return 0;
}

static void layout(Session *s, char *arg) {
    WaniCommand c = wani_command(arg);
    uint32_t id = s->core.board;
    if (*c.argument && !wani_equal(c.word, "default") && !mmm_number(c.word, &id)) {
        mmm_bad_service_command(s);
        return;
    }
    if (*c.argument) {
        if (wani_equal(c.word, "default")) {
            id = 0;
        }
        c.word = c.argument;
    }
    int mode = wani_equal(c.word, "flat")      ? WANI_VIEW_FLAT
               : wani_equal(c.word, "mnotes")  ? WANI_VIEW_MNOTES
               : wani_equal(c.word, "inherit") ? WANI_VIEW_DEFAULT
                                               : -1;
    if (mode >= 0) {
        wani_request(s, WANI_VIEW_SET, id, mode, JOB_WANI_CONFIG);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WANI_LAYOUT, NULL);
    }
}

static void sequencer(Session *s, char *arg) {
    if (!*arg) {
        wani_request(s, WANI_SEQUENCE_GET, 0, 0, JOB_WANI_WINDOW);
        return;
    }
    uint64_t stamp = 0;
    if (!wani_equal(arg, "reset") && !date_filter(arg, &stamp)) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_sequence_request(s, BOARD_WANI, WANI_SEQUENCE_SET, stamp);
    mmm_submit(s, q, JOB_WANI_CONFIG);
}

static void chat_input(Session *s, char *line) {
    if (!strcmp(line, "/leave") || !strcmp(line, ".")) {
        mmm_chat_leave(s, MMM_CHAT_NOTIFY_FIRST);
        home(s);
        wani_menu(s, 1);
    } else if (!strcmp(line, "?")) {
        wani_menu(s, 1);
    } else if (!strcmp(line, "/who")) {
        mmm_chat_control(s, MMM_CHAT_ONLINE);
    } else if (!strncmp(line, "/wire ", 6)) {
        WaniCommand target = wani_command(line + 6);
        if (!mmm_telegram_live(s, target.word, target.argument)) {
            mmm_bad_service_command(s);
        }
    } else if (*line == '/' || !mmm_chat_message(s, MMM_CHAT_SAY, line)) {
        mmm_bad_service_command(s);
    }
}

static int mail_service(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    const char *word = c->word;
    char *arg = c->argument;
    if (!strcmp(word, "S")) {
        wani_save_personal(s, u->article, 1);
        return 1;
    }
    if (!strcmp(word, "V") && u->parent && !*arg) {
        mmm_mail_numbered(s, MMM_MAIL_READ, u->parent);
        return 1;
    }
    if (!strcmp(word, "P") && *u->author && !*arg) {
        mmm_profile(s, u->author);
        return 1;
    }
    if (!strcmp(word, "*") && !*arg) {
        mmm_simple_operation(s, 'm', 'T', 0, JOB_MAIL);
        return 1;
    }
    if ((!strcmp(word, "B") || !strcmp(word, "=") || !*word) && !*arg) {
        mmm_mail_sequence(s, !strcmp(word, "=") ? 0 : u->article, !strcmp(word, "B"));
        return 1;
    }
    if (!strcmp(word, "R") && u->article && !*arg) {
        mmm_mail_numbered(s, MMM_MAIL_REPLY, u->article);
    } else if (wani_equal(word, "r") && !*arg) {
        mmm_ui_mail_command(s, "next", arg);
    } else {
        return mmm_ui_mail_command(s, wani_mail_alias(word), arg);
    }
    return 1;
}

static int file_service(Session *s, const WaniCommand *c) {
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "cd") && *arg == '/') {
        return navigate(s, arg);
    }
    if (wani_equal(word, "cd") && !strcmp(arg, "..")) {
        mmm_file_parent(s);
        return 1;
    }
    if (wani_equal(word, "down") || wani_equal(word, "summary")) {
        if (!mmm_select_file_news(s, arg)) {
            mmm_bad_service_command(s);
            return 1;
        }
        mmm_ui_file_page(s, 0);
        return 1;
    }
    return mmm_ui_filer_command(s, wani_file_alias(word), arg);
}

static int service(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    uint32_t id;
    if (m->screen == MAIL_SCREEN) {
        return mail_service(s, c);
    }
    if (m->screen == FILER_SCREEN) {
        return file_service(s, c);
    }
    if (m->screen == TERM_SCREEN) {
        return mmm_ui_term_command(s, c->word, arg);
    }
    if (m->screen == MANAGE_SCREEN) {
        if (!s->core.admin && !s->core.sigop) {
            session_display_menu_or_notice(s, DISPLAY_WANI_MANAGE_DENIED, NULL);
        } else if (!mmm_ui_manage_command(s, word, arg)) {
            session_display_menu_or_notice(s, DISPLAY_WANI_MANAGE_FAILED, NULL);
        }
        return 1;
    }
    if (m->screen == GAMES_SCREEN) {
        if (!*arg && mmm_number(word, &id)) {
            mmm_games(s, id);
        } else if (!*word || wani_equal(word, "l")) {
            mmm_games(s, 0);
        } else {
            return 0;
        }
        return 1;
    }
    return 0;
}

/* Preserve raw text for prompts, chat and TALK before splitting command words. */
static int raw_input(Session *s, char *line) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    if (u->password_step) {
        password_input(s, line);
        return 1;
    }
    if (u->topic_step) {
        wani_topic_input(s, line);
        return 1;
    }
    if (m->screen == CHAT_SCREEN) {
        chat_input(s, line);
        return 1;
    }
    if (m->screen == TALK_SCREEN) {
        if (!strcmp(line, "/") || !strcmp(line, "q")) {
            home(s);
        } else {
            mmm_conference_line(s, line);
        }
        return 1;
    }
    return 0;
}

static void login_command(Session *s, const WaniCommand *c) {
    const char *word = c->word;
    char *arg = c->argument;
    if (!*word || !strcmp(word, "?") || wani_equal(word, "help")) {
        wani_menu(s, 1);
    } else if (wani_equal(word, "login") || wani_equal(word, "register")) {
        mmm_ui_auth_start(s, arg, wani_equal(word, "login") ? AUTH_LOGIN : AUTH_REGISTER);
    } else if (!*arg) {
        mmm_ui_auth_start(s, word, AUTH_LOGIN);
    } else {
        mmm_bad_service_command(s);
    }
}

static int session_command(Session *s, const WaniCommand *c) {
    const char *word = c->word;
    char *arg = c->argument;
    if (!strcmp(word, "?") || wani_equal(word, "help") || wani_equal(word, "h")) {
        wani_help(s, arg);
        return 1;
    }
    if (wani_equal(word, "off") || wani_equal(word, "bye")) {
        mmm_off(s, 1);
        return 1;
    }
    if (wani_equal(word, "logout")) {
        mmm_ui_shared_logout(s);
        return 1;
    }
    if (wani_equal(word, "topic")) {
        wani_topic_command(s, arg);
        return 1;
    }
    if (wani_equal(word, "rtopic") || wani_equal(word, "rhello")) {
        char reverse[] = "$,1";
        wani_topic_command(s, reverse);
        return 1;
    }
    if (wani_equal(word, "layout")) {
        layout(s, arg);
        return 1;
    }
    if (wani_equal(word, "seqset")) {
        sequencer(s, arg);
        return 1;
    }
    if (wani_equal(word, "subscriptions")) {
        wani_request(s, WANI_SUBSCRIPTIONS, 0, 0, JOB_WANI_SCAN);
        return 1;
    }
    return 0;
}

static int communication_command(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "mail") || wani_equal(word, "postmail")) {
        wani_open_mail(s, arg);
        return 1;
    }
    if (wani_equal(word, "readmail") || wani_equal(word, "check")) {
        m->screen = MAIL_SCREEN;
        u->article = u->parent = 0;
        if (!mmm_ui_mail_command(s,
                                 wani_equal(word, "check") ? "sent"
                                 : *arg                    ? "read"
                                                           : "next",
                                 arg)) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "talk")) {
        mmm_conference_enter(s, arg);
        return 1;
    }
    if (wani_equal(word, "chat") || wani_equal(word, "voice")) {
        mmm_chat_control(s, MMM_CHAT_JOIN);
        return 1;
    }
    if (wani_equal(word, "call") && mmm_chat_message(s, MMM_CHAT_CALL, arg)) {
        return 1;
    }
    if (wani_equal(word, "who")) {
        mmm_chat_control(s, MMM_CHAT_ONLINE);
        return 1;
    }
    return 0;
}

static int profile_command(Session *s, const WaniCommand *c) {
    WaniUi *u = wani(s);
    MmmUi *m = &u->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "passwd")) {
        if (!*arg) {
            u->password_step = 1;
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "prof")) {
        mmm_profile(s, arg);
        return 1;
    }
    if (wani_equal(word, "regprof")) {
        if (!mmm_ui_term_command(s, "set", arg)) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "name") || wani_equal(word, "handle")) {
        char field[90];
        if (mmm_ui_text_valid(arg, 80)) {
            snprintf(field, sizeof(field), "HANDLE %s", arg);
            if (mmm_ui_term_command(s, "set", field)) {
                return 1;
            }
        }
        mmm_bad_service_command(s);
        return 1;
    }
    if ((wani_equal(word, "signature") || wani_equal(word, "regsign")) &&
        mmm_ui_text_valid(arg, 80)) {
        char command[90];
        snprintf(command, sizeof(command), "regsign %s", arg);
        mmm_ui_shared_command(s, command);
        return 1;
    }
    if (wani_equal(word, "protocol")) {
        if (!mmm_ui_transfer_protocol(s, arg)) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "manage")) {
        if (s->core.admin || s->core.sigop) {
            m->screen = MANAGE_SCREEN;
        }
        wani_manage_menu(s);
        return 1;
    }
    return 0;
}

static void change_directory(Session *s, const MmmUi *m, const char *path) {
    if (navigate(s, path)) {
        return;
    }
    if (m->screen == NOTES_SCREEN && *path) {
        board_name(s, path, m->parent);
        return;
    }
    mmm_bad_service_command(s);
}

static int directory_alias(const MmmUi *m, const char *word, const char *name, const char *alias) {
    return wani_equal(word, name) || (wani_equal(word, alias) && m->screen == MAIN_SCREEN);
}

static int navigation_command(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    if (wani_equal(word, "cd") && m->screen != FILER_SCREEN) {
        change_directory(s, m, arg);
        return 1;
    }
    if (wani_equal(word, "open") || wani_equal(word, "read") || wani_equal(word, "fastread") ||
        wani_equal(word, "fast") || wani_equal(word, "cont")) {
        if (!wani_start_scan(s, arg, wani_equal(word, "open"))) {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (wani_equal(word, "g") || wani_equal(word, "game")) {
        mmm_game_selection(s, arg);
        return 1;
    }
    if (directory_alias(m, word, "system", "s")) {
        mmm_ui_open_setup(s);
        return 1;
    }
    if (directory_alias(m, word, "pool", "p")) {
        enter_pool(s, arg);
        return 1;
    }
    if (directory_alias(m, word, "board", "b")) {
        if (*arg) {
            board_name(s, arg, 0);
        } else {
            mmm_ui_root_boards(s);
        }
        return 1;
    }
    return 0;
}

/* In-range row numbers address the current page. Look up names in
 * the current parent, unlike the board command at the top level. */
static void board_directory_input(Session *s, const MmmUi *m, const char *word,
                                  const char *arg, int list) {
    if (wani_equal(word, "more") && m->next) {
        mmm_ui_boards(s, m->next);
    } else if (list) {
        mmm_ui_boards(s, 0);
    } else if (!*arg) {
        uint32_t row;
        if (mmm_number(word, &row) && row <= m->row_count) {
            mmm_ui_board_menu(s, m->rows[row - 1]);
        } else {
            board_name(s, word, m->parent);
        }
    } else {
        mmm_bad_service_command(s);
    }
}

static void directory_command(Session *s, const WaniCommand *c) {
    MmmUi *m = &wani(s)->common;
    const char *word = c->word;
    char *arg = c->argument;
    int list = !*word || wani_equal(word, "l") || wani_equal(word, "dir");
    /* Board keys include case-sensitive scan exits, so they precede directory navigation. */
    if (m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN) {
        wani_board_key(s, word, arg);
        return;
    }
    if (wani_equal(word, "q") || !strcmp(word, "..") || !strcmp(word, "/")) {
        navigate(s, !strcmp(word, "/") ? "/" : "..");
        return;
    }
    if (m->screen == NOTES_SCREEN) {
        board_directory_input(s, m, word, arg, list);
        return;
    }
    if (m->screen == MAIN_SCREEN && list) {
        wani_menu(s, 1);
    } else if (!service(s, c)) {
        mmm_bad_service_command(s);
    }
}

void wani_line(Session *s, char *line) {
    if (raw_input(s, line)) {
        return;
    }
    WaniCommand c = wani_command(line);
    if (wani_equal(c.word, "ui")) {
        mmm_ui_choose_profile(s, c.argument);
        return;
    }
    if (!s->core.user) {
        login_command(s, &c);
        return;
    }
    /* Only unclaimed words fall through to the current virtual directory. */
    if (session_command(s, &c) || communication_command(s, &c) || profile_command(s, &c) ||
        wani_personal_command(s, &c) || navigation_command(s, &c)) {
        return;
    }
    directory_command(s, &c);
}
