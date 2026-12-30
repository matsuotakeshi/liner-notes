#define _POSIX_C_SOURCE 200809L
#include "session_big_model.h"
#include "registration_policy.h"
#include "chat.h"
#include "big_model_input.h"
#include "mmm_input.h"
#include "session_policy_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static BigModelUi *big(Session *s) {
    return s->ui_binding.state;
}

int big_model_ready(const Session *s) {
    return big_model_view(s)->input == BIG_MODEL_READY;
}
int big_model_secret(const Session *s) {
    BigModelInput input = big_model_view(s)->input;
    return input >= BIG_MODEL_OLD_PASSWORD && input <= BIG_MODEL_CONFIRM_PASSWORD;
}

static void main_menu(Session *s) {
    BigModelUi *ui = big(s);
    ui->input = BIG_MODEL_READY;
    ui->shared.screen = MAIN_SCREEN;
    ui->shared.parent = ui->shared.depth = ui->shared.row_count = ui->shared.next = 0;
    big_model_menu(s, 0);
}

static void list_page(Session *s, uint32_t cursor);

static void read_article(Session *s, uint32_t id) {
    BigModelUi *ui = big(s);
    if (ui->shared.screen != OPEN_SCREEN) {
        ui->article_return = ui->shared.screen;
    }
    if (ui->article_return == NEW_SCREEN) {
        mmm_read_global_article(s, id, JOB_READ);
    } else {
        mmm_read_board_article(s, id, 0, JOB_READ);
    }
}

/* Empty results and explicit paging visit boards in the same order. A
 * rejected request is still handled here so the caller does not emit a
 * second message or replace the current page. */
static int continue_news(Session *s, uint32_t next) {
    if (!next && !mmm_scan_advance(&big(s)->shared.scan)) {
        return 0;
    }
    list_page(s, next);
    return 1;
}

void big_model_articles(Session *s, const ArticlePage *page, int read_first) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    if (read_first) {
        if (page->count) {
            read_article(s, page->rows[0].id);
        } else {
            session_display_menu_or_notice(s, DISPLAY_BIG_READ_LAST, NULL);
        }
        return;
    }
    if (ui->list == BIG_MODEL_NEWS && !page->count && continue_news(s, page->next)) {
        return;
    }
    m->screen = ui->list == BIG_MODEL_NEWS ? NEW_SCREEN : INDEX_SCREEN;
    mmm_map_article_page(m, page, NULL);
    m->next = page->next;
    m->stream_at = 0;
    big_model_display_articles(s, page);
}

static void list_page(Session *s, uint32_t cursor) {
    BigModelUi *ui = big(s);
    if (ui->list == BIG_MODEL_BOARD) {
        mmm_ui_browse(s, BROWSE_FLAT_LIST, (MmmBrowseRange){.start = cursor});
        return;
    }
    if (ui->list == BIG_MODEL_FIND) {
        mmm_find_board_articles(s, MMM_FIND_TEXT, ui->query, cursor, JOB_BIG_MODEL_PAGE);
        return;
    }
    const MmmScanEntry *entry = mmm_scan_current(&ui->shared.scan);
    const MmmNewsPage page = {
        .board = entry ? entry->board : ui->news_board,
        .cursor = cursor,
        .scope = entry ? ARTICLE_HERE : ui->scope,
        .since = ui->since,
        .until = ui->until,
        .unread = ui->unread,
        .skip_denied = entry != NULL,
    };
    OperationRequest *q = mmm_news_request(s, MMM_FILTERED_NEWS, page);
    if (mmm_submit(s, q, JOB_BIG_MODEL_PAGE) && ui->list == BIG_MODEL_NEWS) {
        ui->news_cursor = cursor;
    }
}

static void big_model_scanlist(Session *s, const MmmScanList *list) {
    if (!list->custom) {
        session_display_menu_or_notice(s, DISPLAY_BIG_SCAN_DEFAULT, NULL);
        return;
    }
    session_display_scan_rows(s, DISPLAY_SUBSCRIPTION_ROW, list, SCAN_ROWS_MENU);
    if (!list->count) {
        session_display_menu_or_notice(s, DISPLAY_BIG_SCAN_EMPTY, NULL);
    }
}

static void big_model_window(Session *s, uint64_t since, uint64_t until, const MmmScanList *list) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    ui->since = ui->override_date        ? ui->override_since
                : s->core.previous_login ? s->core.previous_login
                                         : since;
    ui->until = until;
    mmm_scan_begin(&m->scan, list);
    if (m->scan.custom && !m->scan.count) {
        ArticlePage empty = {0};
        big_model_articles(s, &empty, 0);
    } else {
        list_page(s, 0);
    }
}

static void set_news_context(Session *s, ArticleScope scope, int unread) {
    BigModelUi *ui = big(s);
    ui->news_return = ui->shared.screen == MAIN_SCREEN ? MAIN_SCREEN : BOARD_SCREEN;
    ui->news_suspended = 0;
    ui->news_board = s->core.board;
    ui->scope = scope;
    ui->unread = unread;
    ui->list = BIG_MODEL_NEWS;
}

static void news(Session *s, ArticleScope scope, int unread, int use_list) {
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q) {
        return;
    }
    q->action = 'c';
    q->scope = use_list;
    if (mmm_submit(s, q, JOB_BIG_MODEL_WINDOW)) {
        set_news_context(s, scope, unread);
    }
}

int big_model_keys(const Session *s) {
    return big_model_view(s)->page.body != NULL;
}

void big_model_key(Session *s, unsigned char ch) {
    if (ch == ' ' || ch == '\r') {
        mmm_next_article_page(s);
    } else if (ch == 'Q' || ch == 'q' || ch == 3) {
        mmm_clear_article_page(s);
    }
    mmm_prompt(s);
}

void big_model_index_recipients(BigModelUi *ui, const ChatPresence *peers,
                                unsigned numbers[CONNECTION_MAX]) {
    ui->recipient_count = 0;
    for (unsigned i = 0; i < peers->count; i++) {
        const ChatPresenceRow *peer = &peers->rows[i];
        if (peer->accepts_telegram) {
            ui->recipients[ui->recipient_count++] = mmm_telegram_target(peer);
            numbers[i] = ui->recipient_count;
        } else {
            numbers[i] = 0;
        }
    }
}

static void big_model_destinations(Session *s) {
    BigModelUi *ui = big(s);
    ChatPresence peers;
    unsigned numbers[CONNECTION_MAX];
    /* BIG-Model also shows the empty list when the query was rejected. */
    mmm_collect_peers(s, &peers);
    big_model_index_recipients(ui, &peers, numbers);
    if (ui->recipient_count) {
        ui->input = BIG_MODEL_DESTINATION;
    }
    if (!session_display_emit_peers(s, peers.rows, peers.count, numbers)) {
        session_impl_queue_text(s, message_text(ui->shared.language, MSG_MENU_UNAVAILABLE));
    }
}

void big_model_set_menu_mode(Session *s, uint32_t mode) {
    big(s)->quiet = mode == MEMBER_MENU_EXPERT;
}

int big_model_catalog_result(Session *s, MmmJob job, const OperationResult *r,
                             const OperationPage *page) {
    switch (job) {
    case JOB_BIG_MODEL_DESTINATIONS:
        big_model_destinations(s);
        break;
    case JOB_BIG_MODEL_WINDOW:
        big_model_window(
            s, r->since, r->until,
            page && page->kind == OPERATION_PAGE_MMM_SCANLIST ? &page->data.mmm_scanlist : NULL);
        break;
    case JOB_BIG_MODEL_LIST:
        if (page && page->kind == OPERATION_PAGE_MMM_SCANLIST) {
            big_model_scanlist(s, &page->data.mmm_scanlist);
        }
        break;
    case JOB_BIG_MODEL_LIST_SAVE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_EXPLORATION_SAVED, NULL);
        break;
    case JOB_BIG_MODEL_MENU:
        big_model_set_menu_mode(s, r->service_number);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MENU_MODE_SAVED, NULL);
        break;
    case JOB_BIG_MODEL_PASSWORD:
        session_display_menu_or_notice(s, DISPLAY_DIALOG_PASSWORD_CHANGED, NULL);
        break;
    case JOB_BIG_MODEL_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            big_model_articles(s, &page->data.articles, 0);
        }
        break;
    default:
        return 0;
    }
    return 1;
}

/** Leave an input prompt without changing the current menu. */
static void finish_input(BigModelUi *ui) {
    ui->input = BIG_MODEL_READY;
    ui->recipient_count = 0;
    ui->destination = (MmmTelegramTarget){0};
}

static void password_line(Session *s, char *line) {
    BigModelUi *ui = big(s);
    int mode = ui->input == BIG_MODEL_OLD_PASSWORD   ? 'o'
               : ui->input == BIG_MODEL_NEW_PASSWORD ? 'p'
                                                     : 'c';
    const MmmPasswordStep step = {.mode = mode,
                                  .cancel = !strcmp(line, "/CANCEL"),
                                  .job = JOB_BIG_MODEL_PASSWORD,
                                  .failure = DISPLAY_AUTH_PASSWORD_CHANGE_FAILED,
                                  .new_prompt = BIG_MODEL_NEW_PASSWORD,
                                  .confirm_prompt = BIG_MODEL_CONFIRM_PASSWORD,
                                  .done_prompt = BIG_MODEL_READY};
    ui->input = mmm_password_step(s, &ui->change, line, step);
}

static int input_line(Session *s, char *line) {
    BigModelUi *ui = big(s);
    if (ui->input == BIG_MODEL_READY) {
        return 0;
    }
    if (big_model_secret(s)) {
        password_line(s, line);
        return 1;
    }
    if (!strcmp(line, "/CANCEL") || (ui->input == BIG_MODEL_DESTINATION && !strcmp(line, "0"))) {
        finish_input(ui);
        return 1;
    }
    uint32_t number;
    switch (ui->input) {
    case BIG_MODEL_DESTINATION:
        if (mmm_number(line, &number) && number <= ui->recipient_count) {
            ui->destination = ui->recipients[number - 1];
            ui->input = BIG_MODEL_TELEGRAM;
        } else {
            mmm_bad_service_command(s);
        }
        break;
    case BIG_MODEL_TELEGRAM:
        if (big_model_telegram_valid(line)) {
            mmm_telegram_send(s, ui->destination, line);
            finish_input(ui);
        } else {
            session_display_menu_or_notice(s, DISPLAY_BIG_TELEGRAM_LIMIT, NULL);
        }
        break;
    case BIG_MODEL_TERM_DATE:
        if (!strcasecmp(line, "reset")) {
            ui->override_date = 0;
            ui->input = BIG_MODEL_READY;
        } else if (big_model_date(line, &ui->override_since)) {
            ui->override_date = 1;
            ui->input = BIG_MODEL_READY;
        } else {
            mmm_bad_service_command(s);
        }
        break;
    default:
        break;
    }
    return 1;
}

static void move_article(Session *s, int previous) {
    const BigModelUi *ui = big_model_view(s);
    uint32_t id = ui->shared.article;
    if (previous && id <= 1) {
        session_display_menu_or_notice(s, DISPLAY_BIG_READ_FIRST, NULL);
        return;
    }
    mmm_ui_browse(s, BROWSE_FLAT_BODY,
                  (MmmBrowseRange){.start = previous ? id - 1 : id + 1, .descending = previous});
}

static int article_number(const char *line, int key, const char *arg, uint32_t *id) {
    return mmm_number(line, id) || (key == 'R' && mmm_number(arg, id));
}

static void board_index(Session *s, int key) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    if (key != 'L' || m->screen != INDEX_SCREEN) {
        ui->list = BIG_MODEL_BOARD;
        list_page(s, 0);
    } else if (m->next) {
        list_page(s, m->next);
    } else {
        session_display_menu_or_notice(s, DISPLAY_BIG_LIST_END, NULL);
    }
}

static int article_action(Session *s, int key, const char *line) {
    MmmUi *m = &big(s)->shared;
    if (key == 'A') {
        mmm_ui_prepare_post(s, m->article);
    } else if (key == 'G' && m->note_parent) {
        read_article(s, m->note_parent);
    } else if (key == 'N' || key == 'P' || !*line) {
        move_article(s, key == 'P');
    } else {
        return 0;
    }
    return 1;
}

static void board_line(Session *s, const char *line, int key, const char *arg) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    uint32_t id;
    if (!strcmp(line, "0")) {
        if (m->screen == OPEN_SCREEN) {
            m->screen = ui->article_return;
        } else if (m->screen == BOARD_SCREEN) {
            mmm_ui_boards(s, 0);
        } else {
            m->screen = BOARD_SCREEN;
        }
    } else if (article_number(line, key, arg, &id)) {
        read_article(s, id);
    } else if (key == 'R' || key == 'L') {
        board_index(s, key);
    } else if (key == 'B') {
        mmm_ui_subboards(s, s->core.board);
    } else if (key == 'W') {
        mmm_ui_prepare_post(s, 0);
    } else if (m->screen == OPEN_SCREEN && article_action(s, key, line)) {
        return;
    } else if (key == 'N' || key == 'X') {
        news(s, key == 'X' ? ARTICLE_SUBTREE : ARTICLE_HERE, 1, 0);
    } else if (key == 'S' && *arg && mmm_ui_text_valid(arg, 80)) {
        ui->list = BIG_MODEL_FIND;
        strcpy(ui->query, arg);
        list_page(s, 0);
    } else if (big_model_date(line, &ui->since)) {
        m->scan.custom = 0;
        set_news_context(s, ARTICLE_HERE, 0);
        ui->until = 0;
        list_page(s, 0);
    } else {
        mmm_bad_service_command(s);
    }
}

static void sig_line(Session *s, const char *line, int key) {
    MmmUi *m = mmm_state(s);
    uint32_t index;
    if (!strcmp(line, "0")) {
        if (mmm_pop_board_parent(m)) {
            mmm_ui_boards(s, 0);
        } else {
            main_menu(s);
        }
    } else if (key == 'L' && m->next) {
        mmm_ui_boards(s, m->next);
    } else if (mmm_number(line, &index) && index <= m->row_count) {
        mmm_ui_board_menu(s, m->rows[index - 1]);
    } else {
        mmm_bad_service_command(s);
    }
}

static int named_service(Session *s, char *line) {
    char *argument = mmm_split_verb(line);
    return mmm_named_service(s, mmm_view(s)->screen, line, argument);
}

static int settings_line(Session *s, char *line, BigModelCommand command) {
    if (!strcmp(line, "1")) {
        mmm_simple_operation(s, '}', 'v', big(s)->quiet ? MEMBER_MENU_STANDARD : MEMBER_MENU_EXPERT,
                             JOB_BIG_MODEL_MENU);
        return 1;
    }
    if (!strcmp(line, "2")) {
        big(s)->input = BIG_MODEL_OLD_PASSWORD;
        return 1;
    }
    if (!strcmp(line, "3")) {
        mmm_profile(s, "");
        return 1;
    }
    if (!strcmp(line, "4")) {
        return mmm_profile_start(s, 0, "", 0);
    }
    if (!strcmp(line, "5")) {
        big(s)->input = BIG_MODEL_TERM_DATE;
        return 1;
    }
    if (command.key == '6' && *command.argument) {
        return mmm_save_scanlist(s, command.argument, JOB_BIG_MODEL_LIST_SAVE);
    }
    if (!strcmp(line, "7")) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'd', 0, JOB_BIG_MODEL_LIST);
        return 1;
    }
    if (!strcmp(line, "8")) {
        MmmScanList defaults = {0};
        big_model_scanlist(s, &defaults);
        return 1;
    }
    if (!strncasecmp(line, "9 ", 2)) {
        const char *mode = line + 2;
        if (strcasecmp(mode, "ON") && strcasecmp(mode, "OFF")) {
            return 0;
        }
        mmm_chat_control(s, !strcasecmp(mode, "ON") ? MMM_CHAT_TALK_ON : MMM_CHAT_TALK_OFF);
        return 1;
    }
    if (!strncmp(line, "10 ", 3)) {
        return mmm_ui_transfer_protocol(s, line + 3);
    }
    return named_service(s, line);
}

static int mail_line(Session *s, char *line, BigModelCommand command) {
    char *arg = command.argument;
    switch (command.key) {
    case 'N':
        mmm_mail_list(s, MAIL_LIST_UNREAD, 0);
        return 1;
    case 'R':
        if (*arg) {
            return mmm_ui_mail_command(s, "read", arg);
        }
        mmm_mail_list(s, MAIL_LIST_INBOX, 0);
        return 1;
    case 'W':
        return mmm_mail_begin(s, arg);
    case 'A':
        return mmm_ui_mail_command(s, "reply", arg);
    case 'K':
        return mmm_ui_mail_command(s, "delete", arg);
    case 'L':
        return mmm_mail_more(s);
    default:
        return named_service(s, line);
    }
}

static int filer_line(Session *s, char *line, BigModelCommand command) {
    const char *arg = command.argument;
    switch (command.key) {
    case 'L':
        return mmm_ui_filer_command(s, "list", arg);
    case 'S':
        return mmm_ui_filer_command(s, "find", arg);
    case 'I':
        return mmm_ui_filer_command(s, "info", arg);
    case 'D':
        return mmm_ui_filer_command(s, "get", arg);
    case 'U':
        return mmm_ui_filer_command(s, "put", arg);
    case 'R':
        return mmm_ui_filer_command(s, "resume", arg);
    default:
        return named_service(s, line);
    }
}

static int service(Session *s, char *line, BigModelCommand command) {
    switch (mmm_view(s)->screen) {
    case MAIL_SCREEN:
        return mail_line(s, line, command);
    case FILER_SCREEN:
        return filer_line(s, line, command);
    case TERM_SCREEN:
        return settings_line(s, line, command);
    default:
        return named_service(s, line);
    }
}

static void friends(Session *s) {
    mmm_simple_operation(s, '&', 'O', 0, JOB_BIG_MODEL_DESTINATIONS);
}

static void sign_in_line(Session *s, char *line) {
    if (!*line || !strcmp(line, "?")) {
        big_model_menu(s, 1);
    } else if (!strcasecmp(line, "register") && members_auto_ids()) {
        mmm_ui_auth_start(s, "", AUTH_REGISTER);
    } else if (!strncasecmp(line, "register ", 9)) {
        mmm_ui_auth_start(s, line + 9, AUTH_REGISTER);
    } else if (!strncasecmp(line, "login ", 6)) {
        mmm_ui_auth_start(s, line + 6, AUTH_LOGIN);
    } else {
        mmm_ui_auth_start(s, line, AUTH_LOGIN);
    }
}

static void chat_line(Session *s, char *line) {
    if (!strcmp(line, "/leave")) {
        mmm_chat_leave(s, MMM_CHAT_NOTIFY_FIRST);
        main_menu(s);
    } else if (!strcmp(line, "/who")) {
        mmm_chat_control(s, MMM_CHAT_ONLINE);
    } else if (!mmm_chat_message(s, MMM_CHAT_SAY, line)) {
        mmm_bad_service_command(s);
    }
}

static void extension_menu(Session *s) {
    big(s)->shared.screen = BIG_MODEL_EXT_SCREEN;
    big_model_menu(s, 1);
}

static int return_command(Session *s, const char *line) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    if (m->screen == NEW_SCREEN && !strcasecmp(line, "q")) {
        ui->news_suspended = 1;
        main_menu(s);
        return 1;
    }
    if ((m->screen == GAMES_SCREEN || m->screen == MANAGE_SCREEN || m->screen == TALK_SCREEN) &&
        !strcmp(line, "0")) {
        extension_menu(s);
        return 1;
    }
    if (m->screen == NEW_SCREEN && !strcmp(line, "0") && ui->news_return == BOARD_SCREEN) {
        mmm_ui_board_menu(s, ui->news_board);
        return 1;
    }
    if (!strcmp(line, "/") ||
        (!strcmp(line, "0") && m->screen != NOTES_SCREEN && m->screen != BOARD_SCREEN &&
         m->screen != INDEX_SCREEN && m->screen != OPEN_SCREEN)) {
        main_menu(s);
        return 1;
    }
    return 0;
}

static void main_line(Session *s, int key, char *arg) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    switch (key) {
    case 'B':
        mmm_ui_boards(s, 0);
        return;
    case 'C':
        mmm_chat_control(s, MMM_CHAT_JOIN);
        return;
    case 'E':
        mmm_off(s, 1);
        return;
    case 'H':
        big_model_help(s, "");
        return;
    case 'M':
        m->screen = MAIL_SCREEN;
        big_model_menu(s, 1);
        return;
    case 'N':
    case 'O':
    case 'X':
        if (key == 'N' && ui->news_suspended && !strcasecmp(arg, "resume")) {
            ui->news_suspended = 0;
            ui->list = BIG_MODEL_NEWS;
            list_page(s, ui->news_cursor);
        } else if (!*arg) {
            news(s, ARTICLE_ALL, key != 'O', key != 'X');
        } else {
            mmm_bad_service_command(s);
        }
        return;
    case 'P':
        m->screen = FILER_SCREEN;
        mmm_file_enter(s, "");
        return;
    case 'T':
        friends(s);
        return;
    case 'U':
        mmm_ui_open_setup(s);
        return;
    case 'W':
        mmm_chat_control(s, MMM_CHAT_ONLINE);
        return;
    case '+':
        extension_menu(s);
        return;
    case 'A':
    case 'D':
    case 'L':
    case 'Q':
    case 'Z':
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BIG_RESERVED, NULL);
        return;
    default:
        mmm_bad_service_command(s);
        break;
    }
}

static void news_line(Session *s, const char *line, int key, const char *arg) {
    MmmUi *m = &big(s)->shared;
    uint32_t id;
    if (article_number(line, key, arg, &id)) {
        for (unsigned i = 0; i < m->row_count; i++) {
            if (m->rows[i] == id) {
                read_article(s, id);
                return;
            }
        }
    } else if (!*line && m->stream_at < m->row_count) {
        read_article(s, m->rows[m->stream_at++]);
        return;
    } else if ((key == 'L' || !*line) && continue_news(s, m->next)) {
        return;
    }
    mmm_bad_service_command(s);
}

static void extension_line(Session *s, char *line) {
    if (!strcasecmp(line, "games")) {
        mmm_games(s, 0);
    } else if (!strcasecmp(line, "talk")) {
        mmm_conference_enter(s, "");
    } else if (!strcasecmp(line, "manage")) {
        mmm_ui_open_management(s);
    } else if (!strncasecmp(line, "draft", 5) && (!line[5] || line[5] == ' ')) {
        mmm_ui_note_draft_command(s, line + 5 + strspn(line + 5, " "));
    } else {
        mmm_bad_service_command(s);
    }
}

/* Chat preserves the original text. In the conference only 0 falls through
 * to the shared return command. Both follow the signed-in help shortcut. */
static int conversation_line(Session *s, const MmmUi *m, char *line) {
    if ((m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN ||
         m->screen == NEW_SCREEN || m->screen == CHAT_SCREEN) &&
        !strcmp(line, "!")) {
        friends(s);
        return 1;
    }
    if (m->screen == CHAT_SCREEN) {
        chat_line(s, line);
        return 1;
    }
    if (m->screen == TALK_SCREEN && strcmp(line, "0")) {
        mmm_conference_line(s, line);
        return 1;
    }
    return 0;
}

void big_model_line(Session *s, char *line) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    if (input_line(s, line)) {
        return;
    }
    if (m->screen != CHAT_SCREEN) {
        line += strspn(line, " \t");
    }
    if ((m->screen == MAIN_SCREEN || !s->core.user) && !strncasecmp(line, "ui", 2) &&
        (!line[2] || line[2] == ' ' || line[2] == '\t')) {
        mmm_ui_choose_profile(s, line + 2 + strspn(line + 2, " \t"));
        return;
    }
    if (!s->core.user) {
        sign_in_line(s, line);
        return;
    }
    if (!strcmp(line, "?")) {
        big_model_help(s, "");
        return;
    }
    if (conversation_line(s, m, line) || return_command(s, line)) {
        return;
    }
    BigModelCommand command = big_model_command(line);
    switch (m->screen) {
    case MAIN_SCREEN:
        main_line(s, command.key, command.argument);
        break;
    case NOTES_SCREEN:
        sig_line(s, line, command.key);
        break;
    case BOARD_SCREEN:
    case INDEX_SCREEN:
    case OPEN_SCREEN:
        board_line(s, line, command.key, command.argument);
        break;
    case NEW_SCREEN:
        news_line(s, line, command.key, command.argument);
        break;
    case GAMES_SCREEN:
        mmm_game_selection(s, line);
        break;
    case BIG_MODEL_EXT_SCREEN:
        extension_line(s, line);
        break;
    default:
        if (!service(s, line, command)) {
            mmm_bad_service_command(s);
        }
        break;
    }
}
