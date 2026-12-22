#include "session_mmm_internal.h"
#include "ktbbs_input.h"
#include "mmm_input.h"
#include "vault_commands.h"
#include "chat.h"
#include "date_filter.h"
#include "terminal_pager.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static KtbbsUi *kt(Session *s) {
    return s->ui_binding.state;
}
static const KtbbsUi *view(const Session *s) {
    return s->ui_binding.state;
}

int ktbbs_ready(const Session *s) {
    return view(s)->question == KT_READY;
}

static void main_menu(Session *s) {
    KtbbsUi *k = kt(s);
    k->shared.screen = MAIN_SCREEN;
    k->question = KT_READY;
    k->reply_after_board = k->mail_advance = k->find_active = 0;
    k->shared.continuous = k->shared.stream_paused = 0;
    k->shared.stream_seen = 0;
    ktbbs_menu(s, 0);
}

int ktbbs_prompt(Session *s) {
    const KtbbsUi *k = view(s);
    const MmmUi *m = &k->shared;
    if (m->input == INPUT_KTBBS_CONFIRM) {
        session_display_menu_or_notice(s, DISPLAY_EDITOR_TITLE_CONFIRM, NULL);
        return 1;
    }
    if (m->input == INPUT_BODY) {
        session_display_menu_or_notice(s, DISPLAY_EDITOR_BODY_PROMPT, NULL);
        return 1;
    }
    if (m->input == INPUT_EDITOR) {
        session_display_menu_or_notice(s, DISPLAY_EDITOR_PROMPT, NULL);
        return 1;
    }
    if (m->input != INPUT_NONE)
        return 0;
    if (k->page_body) {
        session_display_menu_or_notice(s, DISPLAY_READER_MORE, NULL);
        return 1;
    }
    static const DisplayScreen questions[] = {
        [KT_ARTICLE_BOARD] = DISPLAY_KT_ARTICLE_BOARD,
        [KT_FILE_BOARD] = DISPLAY_KT_FILE_BOARD,
        [KT_LIST_START] = DISPLAY_KT_LIST_START,
        [KT_READ_START] = DISPLAY_KT_READ_START,
        [KT_READ_ID] = DISPLAY_KT_READ_ID,
        [KT_REPLY_ID] = DISPLAY_KT_REPLY_ID,
        [KT_SEARCH_KIND] = DISPLAY_KT_SEARCH_KIND,
        [KT_SEARCH_TEXT] = DISPLAY_KT_SEARCH_TEXT,
        [KT_NEWS_DATE] = DISPLAY_DIALOG_NEWS_DATE,
        [KT_MAIL_LIST] = DISPLAY_KT_MAIL_LIST,
        [KT_MAIL_TO] = DISPLAY_DIALOG_MAIL_TO,
        [KT_FILE_TEXT] = DISPLAY_KT_FILE_TEXT,
        [KT_FILE_ID] = DISPLAY_KT_FILE_ID,
        [KT_FILE_UPLOAD] = DISPLAY_KT_FILE_UPLOAD,
        [KT_TELEGRAM_TO] = DISPLAY_KT_TELEGRAM_TO,
        [KT_TELEGRAM_TEXT] = DISPLAY_DIALOG_TELEGRAM_TEXT,
        [KT_DELETE_ID] = DISPLAY_KT_DELETE_ID,
        [KT_DELETE_CONFIRM] = DISPLAY_WITHDRAW_CONFIRM,
        [KT_MAIL_DELETE_CONFIRM] = DISPLAY_KT_MAIL_DELETE_CONFIRM,
        [KT_FILE_NEWS] = DISPLAY_KT_FILE_NEWS,
    };
    if (k->question != KT_READY) {
        session_display_menu_or_notice(s, questions[k->question], NULL);
        return 1;
    }
    if (m->screen == NEW_SCREEN && m->stream_paused) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_NEWS_CONTINUE, NULL);
        return 1;
    }
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
        return 1;
    }
    mmm_area_prompt(s, m->screen);
    return 1;
}

enum { KT_PANEL_ROWS = 48 };

typedef struct {
    SessionMenuGroup groups[16];
    SessionMenuItem items[KT_PANEL_ROWS * 2];
    size_t count;
    size_t used;
} KtbbsPanel;

/* Keys and labels borrow the rendered text until session_menu_groups returns. */
static int panel_item(KtbbsPanel *panel, const SessionMenuItem *item) {
    if (!item->key) {
        return 1;
    }
    if (!strcmp(item->key, "-")) {
        if (panel->count == sizeof(panel->groups) / sizeof(panel->groups[0])) {
            return 0;
        }
        panel->groups[panel->count++] =
            (SessionMenuGroup){item->en, item->ja, panel->items + panel->used, 0};
        return 1;
    }
    if (!panel->count || panel->used == sizeof(panel->items) / sizeof(panel->items[0])) {
        return 0;
    }
    panel->items[panel->used++] = *item;
    panel->groups[panel->count - 1].count++;
    return 1;
}

static void ktbbs_layout(Session *s, DisplayScreen screen) {
    char text[8192];
    char *title = NULL;
    SessionPanelRow rows[KT_PANEL_ROWS] = {0};
    KtbbsPanel panel = {0};
    size_t count = 0;
    const DisplayMenuView view = {.reading = {.children = mmm_view(s)->board_has_children}};
    if (!session_display_render_menu(s, screen, &view, 0, text, sizeof(text)) ||
        !session_menu_panel_rows(text, rows, &count, KT_PANEL_ROWS, &title)) {
        goto invalid;
    }
    /* Keep resource order even when the renderer reduces the column count. */
    for (size_t i = 0; i < count; i++) {
        if (!panel_item(&panel, &rows[i].items[0]) || !panel_item(&panel, &rows[i].items[1])) {
            goto invalid;
        }
    }
    if (panel.count) {
        session_menu_groups(s, title, title, panel.groups, panel.count);
        return;
    }
invalid:
    session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
}

void ktbbs_menu(Session *s, int requested) {
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        return;
    }
    if (mmm_custom_submenu(s, mmm_view(s)->screen))
        return;
    switch (mmm_view(s)->screen) {
    case MAIN_SCREEN:
        if (!view(s)->expert || requested) {
            if (!mmm_custom_main(s)) {
                session_ui_menu_hint(s);
                mmm_extensions_hint(s);
                ktbbs_layout(s, DISPLAY_PANEL_KT_MAIN);
            }
        }
        break;
    case NOTES_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_BOARDS, NULL);
        break;
    case BOARD_SCREEN:
        ktbbs_layout(s, DISPLAY_PANEL_KT_BOARD);
        break;
    case INDEX_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_INDEX, NULL);
        break;
    case OPEN_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_READ, NULL);
        break;
    case MAIL_SCREEN:
        mmm_extensions_hint(s);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_MAIL, NULL);
        break;
    case FILER_SCREEN:
        mmm_extensions_hint(s);
        ktbbs_layout(s, DISPLAY_PANEL_KT_FILE);
        break;
    case CHAT_SCREEN:
        ktbbs_layout(s, DISPLAY_PANEL_KT_CHAT);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_CHAT, NULL);
        break;
    case TERM_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_SETTINGS, NULL);
        break;
    case GAMES_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_GAMES, NULL);
        break;
    case NEW_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_NEWS_MENU, NULL);
        break;
    case MANAGE_SCREEN:
        mmm_manage_menu(s);
        break;
    case TALK_SCREEN:
        mmm_conference_menu(s);
        break;
    case KTBBS_ENTER_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_KT_ENTER_MENU, NULL);
        break;
    case KTBBS_EXT_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_EXTENSIONS_MENU, NULL);
        break;
    default:
        break;
    }
}

void ktbbs_help(Session *s, const char *topic) {
    (void)topic;
    ktbbs_menu(s, 1);
    session_display_menu_or_notice(s, DISPLAY_UI_HELP_DETAILS, NULL);
}

int ktbbs_editor_line(Session *s, char **text) {
    MmmUi *m = mmm_state(s);
    if (m->input != INPUT_EDITOR && m->input != INPUT_KTBBS_CONFIRM)
        return 0;
    KtbbsInput input = ktbbs_input(*text);
    if (m->input == INPUT_EDITOR && !strcasecmp(*text, "save")) {
        *text = "s";
        return 0;
    }
    if (*input.argument)
        return 0;
    if (input.key == '0') {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        return 1;
    }
    if (m->input == INPUT_KTBBS_CONFIRM) {
        if (input.key == 'Y')
            m->input = INPUT_BODY;
        else if (input.key == 'N')
            m->input = INPUT_TITLE;
        else
            session_display_menu_or_notice(s, DISPLAY_KT_TITLE_CHOICE, NULL);
        return 1;
    }
    switch (input.key) {
    case 'S':
        *text = "w";
        break;
    case 'L':
        *text = "p";
        break;
    case 'C':
        *text = "u";
        break;
    case '?':
        session_display_menu_or_notice(s, DISPLAY_EDITOR_HELP, NULL);
        return 1;
    default:
        break;
    }
    return 0;
}

static void choose_board(Session *s, MmmBoardAction action, const char *argument) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    k->board_action = action;
    k->question = KT_ARTICLE_BOARD;
    m->screen = NOTES_SCREEN;
    m->parent = m->depth = 0;
    m->row_count = m->next = 0;
    if (*argument)
        ktbbs_line(s, (char *)argument);
}

int ktbbs_board_ready(Session *s) {
    KtbbsUi *k = kt(s);
    k->question = KT_READY;
    k->title_mode = k->find_active = 0;
    if (!k->reply_after_board)
        return 0;
    k->reply_after_board = 0;
    k->question = KT_REPLY_ID;
    return 1;
}

void ktbbs_render_articles(Session *s, const ArticlePage *page, int title_only) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    m->row_count = page->count;
    m->next = page->next;
    m->screen = title_only && page->count ? OPEN_SCREEN : INDEX_SCREEN;
    k->selected_title = title_only && page->count ? page->rows[0].id : 0;
    if (k->selected_title) {
        m->article = k->selected_title;
        m->note_parent = 0;
    }
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        m->rows[i] = page->rows[i].id;
        rows[i] = (DisplayListRow){.article = &page->rows[i], .number = i + 1};
    }
    size_t displayed = title_only && page->count ? 1 : page->count;
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS,
                                   (DisplayListView){.titles_only = title_only, .next = page->next},
                                   rows, displayed))
        session_display_unavailable(s);
}

int ktbbs_catalog_result(Session *s, MmmJob job, const OperationPage *page) {
    switch (job) {
    case JOB_KTBBS_FIND:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            ktbbs_render_articles(s, &page->data.articles, 0);
        }
        break;
    case JOB_KTBBS_STATUS:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            const DisplayMenuView view = {.row_count = page->data.articles.total};
            session_display_menu_or_notice(s, DISPLAY_KT_ARTICLE_COUNT, &view);
        }
        break;
    default:
        return 0;
    }
    return 1;
}

static void browse(Session *s, MmmBrowse kind, uint32_t start, int reverse) {
    MmmUi *m = mmm_state(s);
    m->search_next = m->search_responses = 0;
    mmm_ui_browse(s, kind, 0, start, reverse, 0);
}

static void find_page(Session *s, uint32_t cursor) {
    KtbbsUi *k = kt(s);
    OperationRequest *q = mmm_request(s, 'Z');
    if (!q)
        return;
    q->action = 3;
    q->scope = ARTICLE_HERE;
    q->cursor = cursor;
    strcpy(q->username, k->find_author ? k->find_text : "*");
    strcpy(q->title, k->find_author ? "*" : k->find_text);
    mmm_submit(s, q, JOB_KTBBS_FIND);
}

void ktbbs_clear_page(Session *s) {
    KtbbsUi *k = kt(s);
    if (k->page_body) {
        OPENSSL_cleanse(k->page_body, strlen(k->page_body));
        free(k->page_body);
    }
    k->page_body = NULL;
    k->page_offset = 0;
    k->page_article = k->page_board = 0;
}

static void next_body_page(Session *s) {
    KtbbsUi *k = kt(s);
    char output[8192];
    int more = terminal_pager_render(k->page_body, &k->page_offset, s->connection.columns,
                                     s->connection.rows, output, sizeof(output));
    if (more >= 0)
        session_impl_queue_text(s, output);
    if (more <= 0) {
        uint32_t id = k->page_article, board = k->page_board;
        ktbbs_clear_page(s);
        OperationRequest *q = more == 0 ? mmm_request(s, 's') : NULL;
        if (q) {
            q->board = board;
            q->number = id;
            mmm_submit(s, q, JOB_SEEN);
        }
    }
}

int ktbbs_page_article(Session *s, const OperationContent *c, const char *body) {
    KtbbsUi *k = kt(s);
    if (k->shared.screen != OPEN_SCREEN || !k->shared.pager)
        return 0;
    ktbbs_clear_page(s);
    size_t length = strlen(body);
    k->page_body = malloc(length + 1);
    if (!k->page_body) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_PAGE_ERROR, NULL);
        return 1;
    }
    memcpy(k->page_body, body, length + 1);
    k->page_article = c->id;
    k->page_board = c->board;
    next_body_page(s);
    return 1;
}

int ktbbs_keys(const Session *s) {
    const KtbbsUi *k = view(s);
    return s->core.user && k->question == KT_READY && k->shared.input == INPUT_NONE &&
           k->shared.screen == OPEN_SCREEN;
}

void ktbbs_key(Session *s, unsigned char ch) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    if (ch >= 'a' && ch <= 'z')
        ch -= 32;
    if (k->page_body) {
        if (ch == '0' || ch == 4)
            ktbbs_clear_page(s);
        else if (ch == ' ' || ch == '\r' || ch == '\n')
            next_body_page(s);
        mmm_prompt(s);
        return;
    }
    uint32_t id = m->article;
    if (ch == '0' || ch == 4) {
        k->selected_title = 0;
        m->screen = BOARD_SCREEN;
        ktbbs_menu(s, 1);
    } else if (ch == '?' || ch == 'H')
        ktbbs_help(s, "read");
    else if (ch == 'D' && !k->selected_title && m->note_parent)
        mmm_ui_read_article(s, m->note_parent);
    else if (ch == 'R' && id)
        mmm_ui_prepare_post(s, id);
    else if ((ch == '\r' || ch == '\n' || ch == ' ') && k->selected_title) {
        k->selected_title = 0;
        mmm_ui_read_article(s, id);
    } else if (id && (ch == '\r' || ch == '\n' || ch == ' ' || ch == 'N' || ch == 'P' ||
                      ch == '+' || ch == '-')) {
        int reverse = k->reverse;
        unsigned step = 1;
        if (ch == 'P')
            reverse = !reverse;
        if (ch == '+' || ch == '-') {
            reverse = ch == '-';
            step = 10;
        }
        if (reverse && id <= step)
            session_display_menu_or_notice(s, DISPLAY_KT_FIRST_ARTICLE, NULL);
        else
            browse(s, k->title_mode ? BROWSE_KTBBS_TITLE : BROWSE_FLAT_BODY,
                   reverse ? id - step : id + step, reverse);
    }
    mmm_prompt(s);
}

void ktbbs_mail_page(Session *s, const MailPage *page) {
    KtbbsUi *k = kt(s);
    k->mail_count = page->count;
    k->mail_at = 0;
    for (unsigned i = 0; i < page->count; i++)
        k->mail_rows[i] = page->rows[i].id;
    if (k->mail_advance && k->mail_count)
        mmm_simple_operation(s, 'm', 'R', k->mail_rows[k->mail_at++], JOB_MAIL);
    k->mail_advance = 0;
}

void ktbbs_mail_read(Session *s, uint32_t id) {
    kt(s)->mail_id = id;
}

void ktbbs_remember_file_children(Session *s, const VaultQueryChildren *page) {
    KtbbsUi *k = kt(s);
    k->file_board_count = (unsigned)page->count;
    for (unsigned i = 0; i < k->file_board_count; i++)
        strcpy(k->file_boards[i], page->rows[i].name);
}

static void news(Session *s, const char *text) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    int continuous = *text == '@';
    if (continuous)
        while (*++text == ' ' || *text == '\t') {
        }
    char date[11];
    uint64_t stamp = 0;
    if (*text && (!ktbbs_date(text, date) || !date_filter(date, &stamp))) {
        session_display_menu_or_notice(s, DISPLAY_KT_DATE_FORMAT, NULL);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (!q)
        return;
    q->action = 'C';
    q->scope = 1;
    if (mmm_submit(s, q, JOB_NEW_BEGIN)) {
        k->question = KT_READY;
        k->news_at = 0;
        m->sequence_override = *text != 0;
        m->session_since = stamp;
        m->continuous = continuous;
        m->stream_paused = m->stream_is_board = 0;
    }
}

static void telegram(Session *s, const char *argument) {
    KtbbsUi *k = kt(s);
    if (!*argument) {
        k->question = KT_TELEGRAM_TO;
        return;
    }
    uint32_t connection;
    if (!ktbbs_id(argument, &connection)) {
        mmm_bad_service_command(s);
        return;
    }
    k->destination = mmm_telegram_select(s, connection);
    k->question = KT_TELEGRAM_TEXT;
}

static void file_mode(Session *s, const char *protocol, const char *argument) {
    if (!mmm_ui_transfer_protocol(s, protocol)) {
        return;
    }
    kt(s)->upload_protocol = 1;
    if (*argument) {
        ktbbs_line(s, (char *)argument);
    } else {
        session_display_menu_or_notice(s, DISPLAY_KT_TRANSFER_DIRECTION, NULL);
    }
}

static void cancel_question(Session *s, KtbbsQuestion question) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    if (question == KT_ARTICLE_BOARD && m->depth) {
        m->parent = m->ancestors[--m->depth];
        mmm_ui_boards(s, 0);
        return;
    }
    k->question = KT_READY;
    if (question == KT_ARTICLE_BOARD || question == KT_FILE_BOARD) {
        main_menu(s);
    }
}

static void article_board_answer(Session *s, const char *line) {
    KtbbsUi *k = kt(s);
    if (!strcmp(line, "?")) {
        mmm_ui_boards(s, 0);
    } else if (!strcasecmp(line, "l") && k->shared.next) {
        mmm_ui_boards(s, k->shared.next);
    } else if (!*line || mmm_ui_text_valid(line, 80)) {
        mmm_ui_enter_board(s, line, k->board_action);
    } else {
        mmm_bad_service_command(s);
    }
}

static void file_board_answer(Session *s, const char *line) {
    KtbbsUi *k = kt(s);
    k->shared.screen = FILER_SCREEN;
    if (!strcasecmp(line, "n")) {
        k->question = KT_FILE_NEWS;
        return;
    }
    uint32_t id;
    int list = !strcmp(line, "?");
    const char *path =
        ktbbs_id(line, &id) && id <= k->file_board_count ? k->file_boards[id - 1] : line;
    mmm_file_enter(s, list || !*line ? "-" : path);
    k->question = list ? KT_FILE_BOARD : KT_READY;
}

static void article_answer(Session *s, KtbbsQuestion question, const char *line) {
    KtbbsUi *k = kt(s);
    uint32_t id = 0;
    switch (question) {
    case KT_LIST_START:
    case KT_READ_START:
        if (*line && !ktbbs_id(line, &id)) {
            return;
        }
        k->question = KT_READY;
        k->reverse = !id;
        k->find_active = 0;
        k->title_mode = question == KT_READ_START;
        browse(s, k->title_mode ? BROWSE_KTBBS_TITLE : BROWSE_FLAT_LIST, id, k->reverse);
        break;
    case KT_READ_ID:
    case KT_REPLY_ID:
        if (!ktbbs_id(line, &id)) {
            return;
        }
        k->question = KT_READY;
        k->selected_title = k->title_mode = 0;
        k->reverse = 0;
        if (question == KT_READ_ID) {
            mmm_ui_read_article(s, id);
        } else {
            mmm_ui_prepare_post(s, id);
        }
        break;
    case KT_SEARCH_KIND:
        if (strcmp(line, "1") && strcmp(line, "2")) {
            return;
        }
        k->find_author = *line == '1';
        k->question = KT_SEARCH_TEXT;
        break;
    case KT_SEARCH_TEXT:
        if (!*line || !mmm_ui_text_valid(line, k->find_author ? 32 : 80)) {
            return;
        }
        strcpy(k->find_text, line);
        k->find_active = 1;
        k->question = KT_READY;
        find_page(s, 0);
        break;
    default:
        break;
    }
}

static void mail_list_answer(Session *s, const char *line) {
    if (*line && strcasecmp(line, "s") && strcasecmp(line, "r")) {
        return;
    }
    KtbbsUi *k = kt(s);
    k->question = KT_READY;
    k->mail_advance = 0;
    mmm_mail_list(s,
                  !*line                           ? MAIL_LIST_ALL
                  : (*line == 's' || *line == 'S') ? MAIL_LIST_SENT
                                                   : MAIL_LIST_INBOX,
                  0);
}

static void file_answer(Session *s, KtbbsQuestion question, char *line) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    if (question == KT_FILE_NEWS) {
        char date[11];
        uint64_t stamp;
        if (!*line) {
            session_display_menu_or_notice(s, DISPLAY_KT_FILE_DATE_REQUIRED, NULL);
            return;
        }
        if (!ktbbs_date(line, date) || !date_filter(date, &stamp)) {
            return;
        }
        strcpy(m->file_filter, date);
        m->file_action = VAULT_CMD_NEWS;
        k->question = KT_READY;
        mmm_ui_file_page(s, 0);
    } else if (question == KT_FILE_ID) {
        uint32_t id;
        if (!ktbbs_id(line, &id)) {
            return;
        }
        k->question = KT_READY;
        mmm_ui_transfer(s, VAULT_DOWNLOAD, id, "");
    } else if (question == KT_FILE_TEXT) {
        if (*line && mmm_ui_filer_command(s, "find", line)) {
            k->question = KT_READY;
        }
    } else if (question == KT_FILE_UPLOAD && mmm_ui_filer_command(s, "put", line)) {
        k->question = KT_READY;
    }
}

static void telegram_answer(Session *s, KtbbsQuestion question, const char *line) {
    KtbbsUi *k = kt(s);
    if (question == KT_TELEGRAM_TO && *line) {
        telegram(s, line);
        return;
    }
    k->question = KT_READY;
    if (!*line) {
        return;
    }
    if (chat_text_valid(line)) {
        mmm_telegram_send(s, k->destination, line);
    } else {
        mmm_bad_service_command(s);
    }
}

static void delete_answer(Session *s, KtbbsQuestion question, const char *line) {
    KtbbsUi *k = kt(s);
    if (question == KT_DELETE_ID) {
        if (ktbbs_id(line, &k->delete_id)) {
            k->question = KT_DELETE_CONFIRM;
        }
        return;
    }
    k->question = KT_READY;
    if (strcasecmp(line, "y")) {
        return;
    }
    if (question == KT_MAIL_DELETE_CONFIRM) {
        mmm_simple_operation(s, 'm', 'D', k->delete_id, JOB_MAIL);
        return;
    }
    OperationRequest *q = mmm_request(s, 'Z');
    if (q) {
        q->action = 1;
        q->cursor = 1;
        q->number = k->delete_id;
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
}

/* Even an invalid answer belongs to its prompt. Only idle input may become a command. */
static int question_line(Session *s, char *line) {
    KtbbsUi *k = kt(s);
    KtbbsQuestion question = k->question;
    if (question == KT_READY) {
        return 0;
    }
    if (!strcmp(line, "0") && question != KT_TELEGRAM_TEXT && question != KT_SEARCH_TEXT) {
        cancel_question(s, question);
        return 1;
    }
    switch (question) {
    case KT_ARTICLE_BOARD:
        article_board_answer(s, line);
        break;
    case KT_FILE_BOARD:
        file_board_answer(s, line);
        break;
    case KT_LIST_START:
    case KT_READ_START:
    case KT_READ_ID:
    case KT_REPLY_ID:
    case KT_SEARCH_KIND:
    case KT_SEARCH_TEXT:
        article_answer(s, question, line);
        break;
    case KT_NEWS_DATE:
        news(s, line);
        break;
    case KT_MAIL_LIST:
        mail_list_answer(s, line);
        break;
    case KT_MAIL_TO:
        if (*line && mmm_ui_mail_command(s, "send", line)) {
            k->question = KT_READY;
        }
        break;
    case KT_FILE_TEXT:
    case KT_FILE_NEWS:
    case KT_FILE_ID:
    case KT_FILE_UPLOAD:
        file_answer(s, question, line);
        break;
    case KT_TELEGRAM_TO:
    case KT_TELEGRAM_TEXT:
        telegram_answer(s, question, line);
        break;
    case KT_DELETE_ID:
    case KT_MAIL_DELETE_CONFIRM:
    case KT_DELETE_CONFIRM:
        delete_answer(s, question, line);
        break;
    default:
        return 0;
    }
    return 1;
}

static void mail_next(Session *s) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    if (k->mail_at < k->mail_count) {
        mmm_simple_operation(s, 'm', 'R', k->mail_rows[k->mail_at++], JOB_MAIL);
    } else if (!k->mail_count || m->service_next) {
        k->mail_advance = 1;
        mmm_mail_list(s, k->mail_count ? m->mail_mode : MAIL_LIST_ALL,
                      k->mail_count ? m->service_next : 0);
    } else {
        session_display_menu_or_notice(s, DISPLAY_KT_MAIL_END, NULL);
    }
}

static int named_command(Session *s, MmmScreen area, char *name, char *argument) {
    MmmUi *m = mmm_state(s);
    int handled = 1;
    if (!strcmp(name, "ui") && (area == MAIN_SCREEN || area == KTBBS_EXT_SCREEN || !s->core.user)) {
        if (area == KTBBS_EXT_SCREEN) {
            m->screen = MAIN_SCREEN;
        }
        mmm_ui_choose_profile(s, argument);
    } else if ((!strcmp(name, "login") || !strcmp(name, "register")) && !s->core.user) {
        if (!*argument && name[0] == 'l') {
            m->input = INPUT_LOGIN;
        } else {
            mmm_ui_auth_start(s, argument, name[0] == 'l' ? AUTH_LOGIN : AUTH_REGISTER);
        }
    } else if (!s->core.user) {
        handled = 0;
    } else if (area == KTBBS_EXT_SCREEN) {
        if (!strcmp(name, "games") && !*argument) {
            mmm_games(s, 0);
        } else if (!strcmp(name, "talk")) {
            mmm_conference_enter(s, argument);
        } else if (!strcmp(name, "draft")) {
            mmm_ui_note_draft_command(s, argument);
        } else if (!strcmp(name, "manage") && (s->core.admin || s->core.sigop)) {
            m->screen = MANAGE_SCREEN;
            mmm_manage_menu(s);
        } else {
            handled = 0;
        }
    } else if (area == TERM_SCREEN && !strcmp(name, "pager")) {
        if (!strcasecmp(argument, "on")) {
            m->pager = 1;
        } else if (!strcasecmp(argument, "off")) {
            m->pager = 0;
        } else if (*argument) {
            handled = 0;
        }
        if (handled) {
            mmm_settings_summary(s);
        }
    } else {
        handled = mmm_named_service(s, area, name, argument);
    }
    return handled;
}

static int extension(Session *s, char *line, MmmScreen area) {
    char name[32];
    size_t n = strcspn(line, " \t");
    char *end = line + n;
    int split = *end != 0;
    char *argument = end;
    if (split) {
        *end = 0;
        argument = end + 1 + strspn(end + 1, " \t");
    }
    int handled = 0;
    if (n < sizeof(name)) {
        for (size_t i = 0; i <= n; i++) {
            char c = line[i];
            name[i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
        }
        handled = named_command(s, area, name, argument);
    }
    /* Unclaimed input, including overlong words, keeps the legacy space separator. */
    if (split) {
        *end = ' ';
    }
    return handled;
}

/* Inline arguments and replies on the following line share the same validation. */
static void ask(Session *s, KtbbsQuestion question, const char *argument) {
    kt(s)->question = question;
    if (*argument) {
        question_line(s, (char *)argument);
    }
}

static void board_line(Session *s, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    uint32_t id;
    if (input.key == '0') {
        if (m->screen == INDEX_SCREEN) {
            m->screen = BOARD_SCREEN;
        } else if (m->depth) {
            m->parent = m->ancestors[--m->depth];
            k->question = KT_ARTICLE_BOARD;
            mmm_ui_boards(s, 0);
        } else {
            main_menu(s);
        }
    } else if (input.key == 'L' && m->screen == INDEX_SCREEN) {
        if (m->next) {
            if (k->find_active) {
                find_page(s, m->next);
            } else {
                browse(s, BROWSE_FLAT_LIST, m->next, k->reverse);
            }
        } else {
            session_display_menu_or_notice(s, DISPLAY_KT_ARTICLE_END, NULL);
        }
    } else if (input.key == 'L' || input.key == 'R') {
        ask(s, input.key == 'L' ? KT_LIST_START : KT_READ_START, input.argument);
    } else if (input.key == 'I') {
        ask(s, KT_READ_ID, input.argument);
    } else if (input.key == 'B') {
        k->question = KT_ARTICLE_BOARD;
        k->board_action = OPEN_BOARD_MENU;
        mmm_ui_subboards(s, s->core.board);
    } else if (input.key == 'S') {
        k->question = KT_SEARCH_KIND;
    } else if (input.key == '#') {
        if (ktbbs_id(input.argument, &id)) {
            mmm_ui_read_article(s, id);
        } else if (!*input.argument) {
            mmm_simple_operation(s, 'L', 0, 0, JOB_KTBBS_STATUS);
        } else {
            mmm_bad_service_command(s);
        }
    } else {
        mmm_bad_service_command(s);
    }
}

static void profile_search(Session *s, const char *argument) {
    MmmUi *m = mmm_state(s);
    if (strlen(argument) > 80) {
        mmm_bad_service_command(s);
        return;
    }
    strcpy(m->profile_filter, argument);
    m->profile_scope = m->profile_group = 0;
    mmm_ui_profile_search(s, 0);
}

static void main_key(Session *s, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    const char *arg = input.argument;
    switch (input.key) {
    case '\r':
    case 'H':
        ktbbs_help(s, "");
        break;
    case 'R':
        choose_board(s, OPEN_BOARD_MENU, arg);
        break;
    case 'E':
        m->screen = KTBBS_ENTER_SCREEN;
        ktbbs_menu(s, 1);
        break;
    case 'N':
        k->question = KT_NEWS_DATE;
        if (*arg) {
            news(s, arg);
        }
        break;
    case 'M':
        m->screen = MAIL_SCREEN;
        m->service_next = 0;
        k->mail_at = k->mail_count = k->mail_id = 0;
        ktbbs_menu(s, 1);
        break;
    case 'F':
        k->file_board_count = 0;
        ask(s, KT_FILE_BOARD, arg);
        break;
    case 'C':
        mmm_chat_request(s, 'J', 0, "");
        break;
    case 'I':
        mmm_ui_open_setup(s);
        break;
    case 'O':
        mmm_profile(s, arg);
        break;
    case 'U':
        profile_search(s, arg);
        break;
    case 'W':
        mmm_chat_request(s, 'O', 0, "");
        break;
    case 'L':
        mmm_simple_operation(s, '!', 'U', 0, JOB_MANAGE);
        break;
    case 'Y':
        session_display_menu_or_notice(
            s, DISPLAY_RUNTIME_VERSION,
            &(DisplayMenuView){.row = &(DisplayListRow){.title = LINER_VERSION_TEXT}});
        break;
    case 'K':
        ask(s, KT_DELETE_ID, arg);
        break;
    case 'G':
        mmm_off(s, 0);
        break;
    case 'X':
        k->expert = !k->expert;
        ktbbs_menu(s, 0);
        break;
    case 'A':
        session_display_menu_or_notice(s, DISPLAY_GUIDE_KT_REGISTRATION, NULL);
        break;
    case '#':
        mmm_settings_summary(s);
        break;
    default:
        mmm_bad_service_command(s);
        break;
    }
}

static void enter_command(Session *s, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    if (input.key == '0') {
        main_menu(s);
    } else if (input.key == 'W' || input.key == 'R') {
        k->reply_after_board = input.key == 'R';
        choose_board(s, k->reply_after_board ? OPEN_BOARD_MENU : OPEN_POST, input.argument);
    } else if (input.key == 'M') {
        k->shared.screen = MAIL_SCREEN;
        ask(s, KT_MAIL_TO, input.argument);
    } else {
        mmm_bad_service_command(s);
    }
}

static void article_command(Session *s, const char *line, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    uint32_t id;
    if (m->screen == INDEX_SCREEN && *line != '#' && ktbbs_id(line, &id) && id <= m->row_count) {
        id = m->rows[id - 1];
    } else if (*line != '#' || !ktbbs_id(line, &id)) {
        board_line(s, input);
        return;
    }
    k->title_mode = k->selected_title = 0;
    mmm_ui_read_article(s, id);
}

static void new_command(Session *s, const char *line, int key) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    uint32_t id;
    if (key == '0') {
        main_menu(s);
    } else if (ktbbs_id(line, &id) && id <= m->row_count) {
        mmm_simple_operation(s, 'Z', 5, m->rows[id - 1], JOB_NEW_READ);
    } else if (key == '\r' && k->news_at < m->row_count) {
        mmm_simple_operation(s, 'Z', 5, m->rows[k->news_at++], JOB_NEW_READ);
    } else if ((key == 'L' || key == '\r') && m->service_next) {
        mmm_new_page(s, m->service_next);
    } else {
        mmm_bad_service_command(s);
    }
}

/* A zero result lets a named mail or file command try the same input. */
static int mail_command(Session *s, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    char *arg = (char *)input.argument;
    uint32_t id;
    switch (input.key) {
    case '\r':
        mail_next(s);
        return 1;
    case '0':
        main_menu(s);
        return 1;
    case 'L':
        ask(s, KT_MAIL_LIST, arg);
        return 1;
    case 'I':
    case 'R':
    case 'K':
        id = k->mail_id;
        if ((*arg && !ktbbs_id(arg, &id)) || !id) {
            return 0;
        }
        if (input.key == 'K') {
            k->delete_id = id;
            k->question = KT_MAIL_DELETE_CONFIRM;
            return 1;
        }
        mmm_simple_operation(s, 'm', input.key == 'R' ? 'Q' : 'R', id, JOB_MAIL);
        return 1;
    case 'S':
        return mmm_ui_mail_command(s, "find", arg);
    case '#':
        session_display_menu_or_notice(s, DISPLAY_KT_MAIL_SCOPE_HELP, NULL);
        return 1;
    default:
        return 0;
    }
}

static int file_command(Session *s, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    char *arg = (char *)input.argument;
    switch (input.key) {
    case '0':
        if (k->upload_protocol) {
            k->upload_protocol = 0;
        } else {
            main_menu(s);
        }
        break;
    case 'L':
        mmm_ui_filer_command(s, "list", arg);
        break;
    case 'S':
        ask(s, KT_FILE_TEXT, arg);
        break;
    case 'X':
        file_mode(s, "xmodem", arg);
        break;
    case 'Y':
        file_mode(s, "ymodem", arg);
        break;
    case 'Z':
        file_mode(s, "zmodem", arg);
        break;
    case 'M':
        file_mode(s, "mlink", arg);
        break;
    case 'D':
        ask(s, KT_FILE_ID, arg);
        break;
    case 'U':
        ask(s, KT_FILE_UPLOAD, arg);
        break;
    case 'H': {
        OperationRequest *q = mmm_request(s, 'Y');
        if (q) {
            q->action = VAULT_CMD_BOARDINFO;
            strcpy(q->title, *m->file_path ? m->file_path : "-");
            mmm_submit(s, q, JOB_FILES);
        }
        break;
    }
    case 'N':
        ask(s, KT_FILE_NEWS, arg);
        break;
    default:
        return 0;
    }
    return 1;
}

static void chat_command(Session *s, const char *line, KtbbsInput input) {
    const char *arg = input.argument;
    if (!strcmp(line, "//")) {
        kt(s)->shared.chatting = 0;
        chat_leave(s->core.id);
        main_menu(s);
    } else if (input.key == 'W' && !*arg) {
        mmm_chat_request(s, 'O', 0, "");
    } else if (input.key == 'T') {
        telegram(s, arg);
    } else if (input.key == 'S' && !*arg) {
        mmm_chat_request(s, 'C', 0, "");
    } else if (input.key == 'O' && *arg) {
        mmm_profile(s, arg);
    } else if (input.key == '?') {
        ktbbs_menu(s, 1);
    } else if (chat_text_valid(line)) {
        mmm_chat_request(s, 'S', 0, line);
    } else {
        mmm_bad_service_command(s);
    }
}

static void extension_service(Session *s, char *line, int key) {
    MmmUi *m = mmm_state(s);
    uint32_t id;
    if (key == '0') {
        m->screen = KTBBS_EXT_SCREEN;
        ktbbs_menu(s, 1);
    } else if (m->screen == TALK_SCREEN) {
        mmm_conference_line(s, line);
    } else if (ktbbs_id(line, &id)) {
        mmm_games(s, id);
    } else if (!*line) {
        mmm_games(s, 0);
    } else {
        mmm_bad_service_command(s);
    }
}

static void screen_command(Session *s, char *line, KtbbsInput input) {
    KtbbsUi *k = kt(s);
    MmmUi *m = &k->shared;
    switch (m->screen) {
    case MAIN_SCREEN:
        if (extension(s, line, MAIN_SCREEN)) {
            return;
        }
        if (!strcmp(line, "!")) {
            m->screen = KTBBS_EXT_SCREEN;
            ktbbs_menu(s, 1);
        } else {
            main_key(s, input);
        }
        return;
    case KTBBS_ENTER_SCREEN:
        enter_command(s, input);
        return;
    case NOTES_SCREEN:
        if (input.key == 'L' && m->next) {
            mmm_ui_boards(s, m->next);
        } else if (input.key == '0') {
            main_menu(s);
        } else {
            mmm_ui_enter_board(s, line, k->board_action);
        }
        return;
    case BOARD_SCREEN:
    case INDEX_SCREEN:
        article_command(s, line, input);
        return;
    case NEW_SCREEN:
        new_command(s, line, input.key);
        return;
    case MAIL_SCREEN:
        if (mail_command(s, input)) {
            return;
        }
        break;
    case FILER_SCREEN:
        if (file_command(s, input)) {
            return;
        }
        break;
    case CHAT_SCREEN:
        chat_command(s, line, input);
        return;
    case GAMES_SCREEN:
    case TALK_SCREEN:
        extension_service(s, line, input.key);
        return;
    case KTBBS_EXT_SCREEN:
    case MANAGE_SCREEN:
    case TERM_SCREEN:
        if (input.key == '0') {
            main_menu(s);
            return;
        }
        if (m->screen == TERM_SCREEN && input.key == 'I') {
            mmm_settings_summary(s);
            return;
        }
        break;
    default:
        break;
    }
    if (!extension(s, line, m->screen)) {
        mmm_bad_service_command(s);
    }
}

static void login_command(Session *s, char *line, KtbbsInput input) {
    if (extension(s, line, MAIN_SCREEN)) {
        return;
    }
    if (input.key == '?' || input.key == 'H' || !*line) {
        ktbbs_menu(s, 1);
    } else if (input.key == 'G' && !*input.argument) {
        mmm_off(s, 1);
    } else {
        mmm_ui_auth_start(s, line, AUTH_LOGIN);
    }
}

void ktbbs_line(Session *s, char *line) {
    KtbbsUi *k = kt(s);
    int chat = k->shared.screen == CHAT_SCREEN;
    if (!chat && k->question != KT_TELEGRAM_TEXT) {
        line += strspn(line, " \t");
    }
    KtbbsInput input = ktbbs_input(line);
    if (chat && (*line == ' ' || *line == '\t')) {
        input.key = 0;
    }
    if (!s->core.user) {
        login_command(s, line, input);
        return;
    }
    if (question_line(s, line)) {
        return;
    }
    if (!chat && !strcmp(line, "?")) {
        ktbbs_help(s, "");
    } else if (!chat && input.key == 'T') {
        telegram(s, input.argument);
    } else {
        screen_command(s, line, input);
    }
}
