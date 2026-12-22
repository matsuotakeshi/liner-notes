#define _POSIX_C_SOURCE 200809L
#include "session_big_model.h"
#include "registration_policy.h"
#include "chat.h"
#include "big_model_input.h"
#include "mmm_input.h"
#include "session_policy_core.h"
#include "terminal_pager.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static BigModelUi *big(Session *s) {
    return s->ui_binding.state;
}
static const BigModelUi *big_view(const Session *s) {
    return s->ui_binding.state;
}

int big_model_ready(const Session *s) {
    return big_view(s)->input == BIG_MODEL_READY;
}
int big_model_secret(const Session *s) {
    BigModelInput input = big_view(s)->input;
    return input >= BIG_MODEL_OLD_PASSWORD && input <= BIG_MODEL_CONFIRM_PASSWORD;
}

int big_model_prompt(Session *s) {
    const BigModelUi *ui = big_view(s);
    if (ui->shared.input != INPUT_NONE)
        return 0;
    if (!s->core.user)
        session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
    else if (ui->input == BIG_MODEL_DESTINATION)
        session_display_menu_or_notice(s, DISPLAY_BIG_TELEGRAM_RECIPIENT, NULL);
    else if (ui->input == BIG_MODEL_TELEGRAM)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_TELEGRAM_TEXT, NULL);
    else if (ui->input == BIG_MODEL_OLD_PASSWORD)
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CURRENT, NULL);
    else if (ui->input == BIG_MODEL_NEW_PASSWORD)
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_NEW, NULL);
    else if (ui->input == BIG_MODEL_CONFIRM_PASSWORD)
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CONFIRM, NULL);
    else if (ui->input == BIG_MODEL_TERM_DATE)
        session_display_menu_or_notice(s, DISPLAY_DIALOG_NEWS_DATE, NULL);
    else if (ui->page_body)
        session_display_menu_or_notice(s, DISPLAY_READER_MORE, NULL);
    else {
        if (ui->shared.screen == TALK_SCREEN)
            return 0;
        mmm_area_prompt(s, ui->shared.screen);
    }
    return 1;
}

static unsigned big_model_width(const Session *s) {
    return terminal_dimensions(s->connection.columns, s->connection.rows).columns - 1;
}

static void big_model_rule(Session *s, unsigned width) {
    char rule[77];
    memset(rule, '=', width);
    memcpy(rule + width, "\r\n", 3);
    session_impl_queue_text(s, rule);
}

static unsigned frame_entry(Session *s, const SessionMenuItem *item, int wrap) {
    char entry[256];
    snprintf(entry, sizeof(entry), "[%s] %s", item->key, item->en);
    if (wrap) {
        session_menu_wrap(s, entry);
        return 0;
    }
    session_impl_queue_text(s, entry);
    return terminal_text_width(entry);
}

static void frame_cell(Session *s, const SessionMenuItem *item, unsigned space) {
    unsigned cells = item ? frame_entry(s, item, 0) : 0;
    char padding[75];
    memset(padding, ' ', space - cells);
    padding[space - cells] = 0;
    session_impl_queue_text(s, padding);
}

static void frame_columns(Session *s, const SessionMenuItem *const *items, size_t count,
                          unsigned frame, unsigned widest) {
    unsigned columns = 3;
    while (columns > 1 && (frame - 4 - 2 * (columns - 1)) / columns < widest) {
        columns--;
    }
    unsigned stride = (frame - 4 - 2 * (columns - 1)) / columns + 2;
    size_t height = (count + columns - 1) / columns;
    for (size_t row = 0; row < height; row++) {
        unsigned used = 2;
        session_impl_queue_text(s, "| ");
        for (unsigned col = 0; col < columns; col++) {
            size_t index = col * height + row;
            unsigned space = col + 1 < columns ? stride : frame - 1 - used;
            frame_cell(s, index < count ? items[index] : NULL, space);
            used += space;
        }
        session_impl_queue_text(s, "|\r\n");
    }
}

/* keys and translated labels have already passed the panel bounds check.
 * Use measured cells for layout and emit each item separately so combining
 * characters cannot overflow a byte buffer sized in display columns. */
static void big_model_frame(Session *s, DisplayScreen screen) {
    char text[8192];
    char *title = NULL;
    SessionPanelRow rows[48] = {0};
    const SessionMenuItem *items[96];
    size_t count = 0;
    size_t nrows = 0;
    if (!session_display_render_menu(s, screen, NULL, 0, text, sizeof(text)) ||
        !session_menu_panel_rows(text, rows, &nrows, 48, &title)) {
        session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
        return;
    }
    unsigned frame = big_model_width(s);
    if (frame > 74) {
        frame = 74;
    }
    unsigned widest = 0;
    for (size_t i = 0; i < nrows; i++) {
        for (unsigned col = 0; col < 2; col++) {
            const SessionMenuItem *item = &rows[i].items[col];
            if (!item->key) {
                continue;
            }
            items[count++] = item;
            unsigned cells = 3 + terminal_text_width(item->key) + terminal_text_width(item->en);
            if (cells > widest) {
                widest = cells;
            }
        }
    }
    session_menu_wrap(s, title);
    big_model_rule(s, frame);
    if (widest > frame - 4) {
        for (size_t i = 0; i < count; i++) {
            frame_entry(s, items[i], 1);
        }
    } else {
        frame_columns(s, items, count, frame, widest);
    }
    big_model_rule(s, frame);
}

void big_model_menu(Session *s, int requested) {
    const BigModelUi *ui = big_view(s);
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        return;
    }
    if (ui->quiet && !requested)
        return;
    if (mmm_custom_submenu(s, ui->shared.screen))
        return;
    switch (ui->shared.screen) {
    case MAIN_SCREEN:
        if (mmm_custom_main(s))
            return;
        big_model_frame(s, DISPLAY_PANEL_BIG_MAIN);
        session_display_menu_or_notice(s, DISPLAY_BIG_MAIN_GUIDE, NULL);
        mmm_extensions_hint(s);
        session_ui_menu_hint(s);
        break;
    case TERM_SCREEN:
        big_model_frame(s, DISPLAY_PANEL_BIG_SETTINGS);
        session_display_menu_or_notice(s, DISPLAY_BIG_SETTINGS_GUIDE, NULL);
        break;
    case NOTES_SCREEN:
    case BOARD_SCREEN:
    case INDEX_SCREEN:
    case OPEN_SCREEN:
    case NEW_SCREEN:
    case MAIL_SCREEN:
    case FILER_SCREEN:
    case CHAT_SCREEN:
    case GAMES_SCREEN:
        session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
        break;
    case MANAGE_SCREEN:
        mmm_manage_menu(s);
        break;
    case TALK_SCREEN:
        mmm_conference_menu(s);
        break;
    case BIG_MODEL_EXT_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_EXTENSIONS_MENU, NULL);
        mmm_extensions_hint(s);
        break;
    default:
        break;
    }
}

void big_model_help(Session *s, const char *topic) {
    (void)topic;
    big_model_menu(s, 1);
    if (big_view(s)->shared.screen == MAIN_SCREEN)
        session_display_menu_or_notice(s, DISPLAY_UI_HELP_DETAILS, NULL);
}

static void main_menu(Session *s) {
    BigModelUi *ui = big(s);
    ui->input = BIG_MODEL_READY;
    ui->shared.screen = MAIN_SCREEN;
    ui->shared.parent = ui->shared.depth = ui->shared.row_count = ui->shared.next = 0;
    big_model_menu(s, 0);
}

static void list_page(Session *s, uint32_t cursor);

static unsigned sender_width(const Session *s) {
    return big_model_width(s) < 51 ? 7 : 14;
}

typedef struct {
    char number[16], date[9], clock[9], sender[48], title[81];
} BigArticleFields;

static DisplayListView article_layout(const Session *s, unsigned digits) {
    static const char padding[] = "        ";
    unsigned limit = sender_width(s);
    return (DisplayListView){.compact = big_model_width(s) < 51,
                             .column_padding = padding + sizeof(padding) - 1 - (digits - 3),
                             .sender_padding = padding + sizeof(padding) - 1 - (limit - 6)};
}

static DisplayListRow article_fields(const Session *s, unsigned digits,
                                     const ArticleSummary *article, uint64_t timestamp,
                                     const char *author, const char *title, int full_title,
                                     BigArticleFields *fields) {
    unsigned width = big_model_width(s), limit = sender_width(s);
    unsigned number = big_model_number_width(article->id);
    snprintf(fields->number, sizeof(fields->number), "%0*u%*s", (int)number, article->id,
             (int)(digits - number), "");
    big_model_article_time(timestamp, fields->date, fields->clock);
    size_t bytes = terminal_wrap_prefix(author, strlen(author), limit);
    memcpy(fields->sender, author, bytes);
    fields->sender[bytes] = 0;
    const char *full_author = full_title && author[bytes] ? author : NULL;
    int truncated = 0;
    if (width >= 51) {
        unsigned pad = limit - terminal_text_width(fields->sender);
        memset(fields->sender + bytes, ' ', pad);
        fields->sender[bytes + pad] = 0;
        unsigned remaining = width - digits - 23 - limit;
        if (!full_title && terminal_text_width(title) > remaining) {
            bytes = terminal_wrap_prefix(title, strlen(title), remaining - 1);
            memcpy(fields->title, title, bytes);
            fields->title[bytes] = 0;
            title = fields->title;
            truncated = 1;
        }
    }
    return (DisplayListRow){.article = article,
                            .number_text = fields->number,
                            .title = title,
                            .date = fields->date,
                            .clock = fields->clock,
                            .author = fields->sender,
                            .full_author = full_author,
                            .truncated = truncated};
}

void big_model_header(Session *s, uint32_t id, uint64_t timestamp, const char *author,
                      const char *title) {
    const unsigned digits = big_model_number_width(id);
    DisplayListView view = article_layout(s, digits);
    view.details = 1;
    ArticleSummary article = {.id = id};
    BigArticleFields fields;
    DisplayListRow row = article_fields(s, digits, &article, timestamp, author, title, 1, &fields);
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, view, &row, 1))
        session_display_unavailable(s);
}

static void read_article(Session *s, uint32_t id) {
    BigModelUi *ui = big(s);
    if (ui->shared.screen != OPEN_SCREEN)
        ui->article_return = ui->shared.screen;
    OperationRequest *q = mmm_request(s, 'Z');
    if (!q)
        return;
    q->action = 5;
    q->number = id;
    q->scope = ui->article_return == NEW_SCREEN ? 0 : 1;
    mmm_submit(s, q, JOB_READ);
}

void big_model_articles(Session *s, const ArticlePage *page, int read_first) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    if (read_first) {
        if (page->count)
            read_article(s, page->rows[0].id);
        else
            session_display_menu_or_notice(s, DISPLAY_BIG_READ_LAST, NULL);
        return;
    }
    if (ui->list == BIG_MODEL_NEWS && !page->count) {
        if (page->next) {
            list_page(s, page->next);
            return;
        }
        if (m->scan_custom && m->scan_at + 1 < m->scan_count) {
            m->scan_at++;
            list_page(s, 0);
            return;
        }
    }
    m->screen = ui->list == BIG_MODEL_NEWS ? NEW_SCREEN : INDEX_SCREEN;
    m->row_count = page->count;
    m->next = page->next;
    m->stream_at = 0;
    unsigned digits = 5;
    for (unsigned i = 0; i < page->count; i++) {
        unsigned needed = big_model_number_width(page->rows[i].id);
        if (needed > digits)
            digits = needed;
        m->rows[i] = page->rows[i].id;
    }
    DisplayListView view = article_layout(s, digits);
    view.scan = ui->list == BIG_MODEL_NEWS;
    view.unread_only = ui->unread;
    view.scan_all = ui->scope == ARTICLE_ALL;
    view.scan_subtree = ui->scope == ARTICLE_SUBTREE;
    view.scan_position = m->scan_at + 1;
    view.scan_total = m->scan_custom ? m->scan_count : 0;
    view.next = page->next || (view.scan && m->scan_custom && m->scan_at + 1 < m->scan_count);
    view.show_footer = 1;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    BigArticleFields fields[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *row = &page->rows[i];
        rows[i] =
            article_fields(s, digits, row, row->created, row->author, row->title, 0, &fields[i]);
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, view, rows, page->count))
        session_display_unavailable(s);
}

static void list_page(Session *s, uint32_t cursor) {
    BigModelUi *ui = big(s);
    if (ui->list == BIG_MODEL_BOARD) {
        mmm_ui_browse(s, BROWSE_FLAT_LIST, 0, cursor, 0, 0);
        return;
    }
    OperationRequest *q = mmm_request(s, ui->list == BIG_MODEL_FIND ? 'Z' : BOARD_NOTE_VIEW);
    if (!q)
        return;
    q->cursor = cursor;
    if (ui->list == BIG_MODEL_FIND) {
        q->action = 3;
        q->scope = ARTICLE_HERE;
        strcpy(q->username, "*");
        strcpy(q->title, ui->query);
    } else {
        const MmmUi *m = &ui->shared;
        q->action = 'n';
        q->scope = ui->scope;
        q->board = ui->news_board;
        q->since = ui->since;
        q->until = ui->until;
        q->notes_unread = ui->unread;
        if (m->scan_custom && m->scan_at < m->scan_count) {
            q->board = m->scan_boards[m->scan_at];
            q->scope = ARTICLE_HERE;
            q->number = 1;
        }
    }
    if (mmm_submit(s, q, JOB_BIG_MODEL_PAGE) && ui->list == BIG_MODEL_NEWS)
        ui->news_cursor = cursor;
}

static void big_model_scanlist(Session *s, const MmmScanList *list) {
    if (!list->custom) {
        session_display_menu_or_notice(s, DISPLAY_BIG_SCAN_DEFAULT, NULL);
        return;
    }
    for (unsigned i = 0; i < list->count; i++) {
        const DisplayListRow row = {.id = list->rows[i].board, .title = list->rows[i].title};
        session_display_menu_or_notice(s, DISPLAY_SUBSCRIPTION_ROW,
                                       &(DisplayMenuView){.row = &row});
    }
    if (!list->count)
        session_display_menu_or_notice(s, DISPLAY_BIG_SCAN_EMPTY, NULL);
}

static void big_model_window(Session *s, uint64_t since, uint64_t until, const MmmScanList *list) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    ui->since = ui->override_date        ? ui->override_since
                : s->core.previous_login ? s->core.previous_login
                                         : since;
    ui->until = until;
    m->scan_at = 0;
    m->scan_count = list ? list->count : 0;
    m->scan_custom = list && list->custom;
    for (unsigned i = 0; i < m->scan_count; i++)
        m->scan_boards[i] = list->rows[i].board;
    if (m->scan_custom && !m->scan_count) {
        ArticlePage empty = {0};
        big_model_articles(s, &empty, 0);
    } else
        list_page(s, 0);
}

static void news(Session *s, ArticleScope scope, int unread, int use_list) {
    BigModelUi *ui = big(s);
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    q->action = 'c';
    q->scope = use_list;
    if (mmm_submit(s, q, JOB_BIG_MODEL_WINDOW)) {
        ui->news_return = ui->shared.screen == MAIN_SCREEN ? MAIN_SCREEN : BOARD_SCREEN;
        ui->news_suspended = 0;
        ui->news_board = s->core.board;
        ui->scope = scope;
        ui->unread = unread;
        ui->list = BIG_MODEL_NEWS;
    }
}

void big_model_clear_page(Session *s) {
    BigModelUi *ui = big(s);
    if (ui->page_body) {
        OPENSSL_cleanse(ui->page_body, strlen(ui->page_body));
        free(ui->page_body);
    }
    ui->page_body = NULL;
    ui->page_offset = 0;
    ui->page_id = ui->page_board = 0;
}

static void body_page(Session *s) {
    BigModelUi *ui = big(s);
    char output[8192];
    int more = terminal_pager_render(ui->page_body, &ui->page_offset, s->connection.columns,
                                     s->connection.rows, output, sizeof(output));
    if (more >= 0)
        session_impl_queue_text(s, output);
    if (more > 0)
        return;
    uint32_t id = ui->page_id, board = ui->page_board;
    big_model_clear_page(s);
    OperationRequest *q = more == 0 ? mmm_request(s, 's') : NULL;
    if (q) {
        q->board = board;
        q->number = id;
        mmm_submit(s, q, JOB_SEEN);
    }
}

int big_model_article_body(Session *s, const OperationContent *article, const char *body) {
    BigModelUi *ui = big(s);
    if (!ui->shared.pager)
        return 0;
    big_model_clear_page(s);
    size_t length = strlen(body);
    ui->page_body = malloc(length + 1);
    if (!ui->page_body) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_BIG_PAGE_UNAVAILABLE, NULL);
        return 1;
    }
    memcpy(ui->page_body, body, length + 1);
    ui->page_id = article->id;
    ui->page_board = article->board;
    body_page(s);
    return 1;
}

int big_model_keys(const Session *s) {
    return big_view(s)->page_body != NULL;
}

void big_model_key(Session *s, unsigned char ch) {
    if (ch == ' ' || ch == '\r')
        body_page(s);
    else if (ch == 'Q' || ch == 'q' || ch == 3)
        big_model_clear_page(s);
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
    size_t length = strlen(line);
    const MmmPasswordStep step = {.mode = mode,
                                  .cancel = !strcmp(line, "/CANCEL"),
                                  .job = JOB_BIG_MODEL_PASSWORD,
                                  .failure = DISPLAY_AUTH_PASSWORD_CHANGE_FAILED};
    PasswordAction action = mmm_password_step(s, &ui->change, line, step);
    if (action == PASSWORD_STORE_OLD) {
        ui->input = BIG_MODEL_NEW_PASSWORD;
    } else if (action == PASSWORD_STORE_NEW) {
        ui->input = BIG_MODEL_CONFIRM_PASSWORD;
    } else {
        ui->input = BIG_MODEL_READY;
        OPENSSL_cleanse(&ui->change, sizeof(ui->change));
    }
    OPENSSL_cleanse(line, length);
}

static int input_line(Session *s, char *line) {
    BigModelUi *ui = big(s);
    if (ui->input == BIG_MODEL_READY)
        return 0;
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
        } else
            mmm_bad_service_command(s);
        break;
    case BIG_MODEL_TELEGRAM:
        if (big_model_telegram_valid(line)) {
            mmm_telegram_send(s, ui->destination, line);
            finish_input(ui);
        } else
            session_display_menu_or_notice(s, DISPLAY_BIG_TELEGRAM_LIMIT, NULL);
        break;
    case BIG_MODEL_TERM_DATE:
        if (!strcasecmp(line, "reset")) {
            ui->override_date = 0;
            ui->input = BIG_MODEL_READY;
        } else if (big_model_date(line, &ui->override_since)) {
            ui->override_date = 1;
            ui->input = BIG_MODEL_READY;
        } else
            mmm_bad_service_command(s);
        break;
    default:
        break;
    }
    return 1;
}

static void move_article(Session *s, int previous) {
    const BigModelUi *ui = big_view(s);
    uint32_t id = ui->shared.article;
    if (previous && id <= 1) {
        session_display_menu_or_notice(s, DISPLAY_BIG_READ_FIRST, NULL);
        return;
    }
    mmm_ui_browse(s, BROWSE_FLAT_BODY, 0, previous ? id - 1 : id + 1, previous, 0);
}

static void board_line(Session *s, const char *line, int key, char *arg) {
    BigModelUi *ui = big(s);
    MmmUi *m = &ui->shared;
    uint32_t id;
    if (!strcmp(line, "0")) {
        if (m->screen == OPEN_SCREEN)
            m->screen = ui->article_return;
        else if (m->screen == BOARD_SCREEN)
            mmm_ui_boards(s, 0);
        else
            m->screen = BOARD_SCREEN;
    } else if (mmm_number(line, &id) || (key == 'R' && mmm_number(arg, &id)))
        read_article(s, id);
    else if (key == 'R' || key == 'L') {
        if (m->screen == INDEX_SCREEN && key == 'L' && m->next)
            list_page(s, m->next);
        else if (m->screen == INDEX_SCREEN && key == 'L')
            session_display_menu_or_notice(s, DISPLAY_BIG_LIST_END, NULL);
        else {
            ui->list = BIG_MODEL_BOARD;
            list_page(s, 0);
        }
    } else if (key == 'B')
        mmm_ui_subboards(s, s->core.board);
    else if (key == 'W')
        mmm_ui_prepare_post(s, 0);
    else if (m->screen == OPEN_SCREEN && key == 'A')
        mmm_ui_prepare_post(s, m->article);
    else if (m->screen == OPEN_SCREEN && key == 'G' && m->note_parent)
        read_article(s, m->note_parent);
    else if (m->screen == OPEN_SCREEN && (key == 'N' || key == 'P' || !*line))
        move_article(s, key == 'P');
    else if (key == 'N' || key == 'X')
        news(s, key == 'X' ? ARTICLE_SUBTREE : ARTICLE_HERE, 1, 0);
    else if (key == 'S' && *arg && mmm_ui_text_valid(arg, 80)) {
        ui->list = BIG_MODEL_FIND;
        strcpy(ui->query, arg);
        list_page(s, 0);
    } else if (big_model_date(line, &ui->since)) {
        m->scan_custom = 0;
        ui->news_suspended = 0;
        ui->news_return = BOARD_SCREEN;
        ui->news_board = s->core.board;
        ui->list = BIG_MODEL_NEWS;
        ui->scope = ARTICLE_HERE;
        ui->until = 0;
        ui->unread = 0;
        list_page(s, 0);
    } else
        mmm_bad_service_command(s);
}

static void sig_line(Session *s, const char *line, int key) {
    MmmUi *m = mmm_state(s);
    uint32_t index;
    if (!strcmp(line, "0")) {
        if (m->depth) {
            m->parent = m->ancestors[--m->depth];
            mmm_ui_boards(s, 0);
        } else
            main_menu(s);
    } else if (key == 'L' && m->next)
        mmm_ui_boards(s, m->next);
    else if (mmm_number(line, &index) && index <= m->row_count) {
        char id[16];
        snprintf(id, sizeof(id), "#%u", m->rows[index - 1]);
        mmm_ui_enter_board(s, id, OPEN_BOARD_MENU);
    } else
        mmm_bad_service_command(s);
}

static int save_scanlist(Session *s, char *arg) {
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return 1;
    q->action = 'w';
    int valid = !strcasecmp(arg, "reset") || (*arg && mmm_scanlist_parse(arg, &q->mmm_scanlist));
    if (valid)
        mmm_submit(s, q, JOB_BIG_MODEL_LIST_SAVE);
    else
        free(q);
    return valid;
}

static int named_service(Session *s, char *line) {
    char *argument = mmm_split_verb(line);
    return mmm_named_service(s, mmm_view(s)->screen, line, argument);
}

static int settings_line(Session *s, char *line, int key, char *arg) {
    MmmUi *m = mmm_state(s);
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
        m->profile_scope = m->profile_group = 0;
        m->profile_filter[0] = 0;
        mmm_ui_profile_search(s, 0);
        return 1;
    }
    if (!strcmp(line, "5")) {
        big(s)->input = BIG_MODEL_TERM_DATE;
        return 1;
    }
    if (key == '6' && *arg) {
        return save_scanlist(s, arg);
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
        mmm_chat_request(s, 'P', 0, !strcasecmp(mode, "ON") ? "/TALK ON" : "/TALK OFF");
        return 1;
    }
    if (!strncmp(line, "10 ", 3)) {
        return mmm_ui_transfer_protocol(s, line + 3);
    }
    return named_service(s, line);
}

static int service(Session *s, char *line, int key, char *arg) {
    MmmUi *m = mmm_state(s);
    if (m->screen == MAIL_SCREEN) {
        if (key == 'R') {
            return mmm_ui_mail_command(s, *arg ? "read" : "inbox", arg);
        }
        if (key == 'W') {
            return mmm_ui_mail_command(s, "send", arg);
        }
        if (key == 'N') {
            return mmm_ui_mail_command(s, "unread", arg);
        }
        if (key == 'A') {
            return mmm_ui_mail_command(s, "reply", arg);
        }
        if (key == 'K') {
            return mmm_ui_mail_command(s, "delete", arg);
        }
        if (key == 'L') {
            return mmm_ui_mail_command(s, "more", arg);
        }
    } else if (m->screen == FILER_SCREEN) {
        if (key == 'L') {
            return mmm_ui_filer_command(s, "list", arg);
        }
        if (key == 'S') {
            return mmm_ui_filer_command(s, "find", arg);
        }
        if (key == 'I') {
            return mmm_ui_filer_command(s, "info", arg);
        }
        if (key == 'D') {
            return mmm_ui_filer_command(s, "get", arg);
        }
        if (key == 'U') {
            return mmm_ui_filer_command(s, "put", arg);
        }
        if (key == 'R') {
            return mmm_ui_filer_command(s, "resume", arg);
        }
    } else if (m->screen == TERM_SCREEN) {
        return settings_line(s, line, key, arg);
    }
    return named_service(s, line);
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
        chat_leave(s->core.id);
        big(s)->shared.chatting = 0;
        main_menu(s);
    } else if (!strcmp(line, "/who")) {
        mmm_chat_request(s, 'O', 0, "");
    } else if (chat_text_valid(line)) {
        mmm_chat_request(s, 'S', 0, line);
    } else {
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
        char name[16];
        snprintf(name, sizeof(name), "#%u", ui->news_board);
        mmm_ui_enter_board(s, name, OPEN_BOARD_MENU);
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
        mmm_chat_request(s, 'J', 0, "");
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
        mmm_chat_request(s, 'O', 0, "");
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
    if (mmm_number(line, &id) || (key == 'R' && mmm_number(arg, &id))) {
        for (unsigned i = 0; i < m->row_count; i++) {
            if (m->rows[i] == id) {
                read_article(s, id);
                return;
            }
        }
    } else if (!*line && m->stream_at < m->row_count) {
        read_article(s, m->rows[m->stream_at++]);
        return;
    } else if (key == 'L' || !*line) {
        if (m->next) {
            list_page(s, m->next);
            return;
        }
        if (m->scan_custom && m->scan_at + 1 < m->scan_count) {
            m->scan_at++;
            list_page(s, 0);
            return;
        }
    }
    mmm_bad_service_command(s);
}

static void extension_line(Session *s, char *line) {
    if (!strcasecmp(line, "games")) {
        mmm_games(s, 0);
    } else if (!strcasecmp(line, "talk")) {
        mmm_conference_enter(s, "");
    } else if (!strcasecmp(line, "manage")) {
        big(s)->shared.screen = MANAGE_SCREEN;
        mmm_manage_menu(s);
    } else if (!strncasecmp(line, "draft", 5) && (!line[5] || line[5] == ' ')) {
        mmm_ui_note_draft_command(s, line + 5 + strspn(line + 5, " "));
    } else {
        mmm_bad_service_command(s);
    }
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
    if ((m->screen == BOARD_SCREEN || m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN ||
         m->screen == NEW_SCREEN || m->screen == CHAT_SCREEN) &&
        !strcmp(line, "!")) {
        friends(s);
        return;
    }
    if (m->screen == CHAT_SCREEN) {
        chat_line(s, line);
        return;
    }
    if (m->screen == TALK_SCREEN && strcmp(line, "0")) {
        mmm_conference_line(s, line);
        return;
    }
    if (return_command(s, line)) {
        return;
    }
    BigModelCommand command = big_model_command(line);
    uint32_t id;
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
        if (mmm_number(line, &id) || !*line) {
            mmm_games(s, *line ? id : 0);
        } else {
            mmm_bad_service_command(s);
        }
        break;
    case BIG_MODEL_EXT_SCREEN:
        extension_line(s, line);
        break;
    default:
        if (!service(s, line, command.key, command.argument)) {
            mmm_bad_service_command(s);
        }
        break;
    }
}
