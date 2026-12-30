#define _POSIX_C_SOURCE 200809L
#include "session_wwiv.h"
#include "mmm_input.h"
#include "terminal_pager.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

static uint32_t read_board(const Session *s) {
    const WwivUi *u = wwiv_view(s);
    return u->scan ? u->reading_board : s->core.board;
}

/** A scan changes the target board, but not the board where the role was acquired. */
static OperationRequest *reader_request(Session *s, char op) {
    OperationRequest *q = mmm_request(s, op);
    if (q) {
        q->board = read_board(s);
        q->role_board = s->core.board;
    }
    return q;
}

static void title_page(Session *s, uint32_t cursor) {
    WwivUi *u = wwiv_state(s);
    OperationRequest *q = reader_request(s, BOARD_WWIV);
    if (!q) {
        return;
    }
    q->action = WWIV_TITLES;
    q->cursor = cursor;
    strcpy(q->title, u->filter);
    if (mmm_submit(s, q, JOB_WWIV_TITLES)) {
        u->title_list = 1;
    }
}

static void read_id(Session *s, uint32_t id) {
    OperationRequest *q = mmm_scan_article_request(s, read_board(s));
    if (q) {
        q->number = id;
        mmm_submit(s, q, JOB_WWIV_BODY);
    }
}

static void next_message(Session *s, uint32_t cursor) {
    WwivUi *u = wwiv_state(s);
    OperationRequest *q = reader_request(s, BOARD_NOTE_VIEW);
    if (!q) {
        return;
    }
    q->action = u->scan ? 'n' : 'F';
    q->cursor = cursor;
    q->notes_unread = u->scan != WWIV_IDLE;
    if (!mmm_submit(s, q, JOB_WWIV_NEXT) && u->scan) {
        wwiv_home(s);
    }
}

static void reset_position(WwivUi *u) {
    u->common.article = 0;
    u->cursor = 0;
    u->title_next = 0;
}

/** Only scans discard the filter before a request. S keeps it until a new text search. */
static void reset_scan_position(WwivUi *u) {
    reset_position(u);
    u->filter[0] = 0;
}

static void scan_next_board(Session *s) {
    WwivUi *u = wwiv_state(s);
    reset_scan_position(u);
    if (u->scan_index < u->scan_count) {
        u->reading_board = u->scan_boards[u->scan_index++];
        next_message(s, 0);
    } else if (!u->scan_custom && u->scan_page_next) {
        mmm_submit_board_page(s, 0, u->scan_page_next, 1, JOB_WWIV_SCAN_BOARDS);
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
    reset_scan_position(u);
    if (scope == WWIV_SCAN_BOARD) {
        u->reading_board = s->core.board;
        next_message(s, 0);
        return;
    }
    u->scan_count = u->scan_index = 0;
    u->scan_page_next = UINT32_MAX;
    u->scan_custom = 0;
    if (wwiv_setting(s, WWIV_SCANLIST_GET, NULL, 0)) {
        u->scan_selected = 1;
    } else {
        wwiv_home(s);
    }
}

static void post(Session *s, uint32_t parent) {
    MmmUi *m = mmm_state(s);
    OperationRequest *q = reader_request(s, 'e');
    if (!q) {
        return;
    }
    q->number = parent;
    uint32_t board = q->board;
    if (mmm_submit(s, q, JOB_PREPARE)) {
        m->post_parent = parent;
        m->note_board = board;
    }
}

/** Enter follows the article cursor before considering a title continuation. */
static void continue_reading(Session *s) {
    const WwivUi *u = wwiv_view(s);
    if (u->scan || u->common.article || u->reading) {
        next_message(s, u->cursor);
    } else if (u->title_list && u->title_next) {
        title_page(s, u->title_next);
    } else {
        mmm_bad_service_command(s);
    }
}

void wwiv_reading_line(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    MmmUi *m = &u->common;
    uint32_t id;
    if (wwiv_key(c, "Q") && !*c.argument) {
        wwiv_home(s);
    } else if (wwiv_key(c, "B") && !*c.argument && u->scan == WWIV_SCAN_ALL) {
        scan_next_board(s);
    } else if (wwiv_key(c, "")) {
        continue_reading(s);
    } else if (wwiv_key(c, "T") && !*c.argument) {
        u->filter[0] = 0;
        title_page(s, 0);
    } else if (wwiv_key(c, "MORE") && !*c.argument && u->title_next) {
        title_page(s, u->title_next);
    } else if (!*c.argument && mmm_number(c.key, &id)) {
        read_id(s, id);
    } else if (wwiv_key(c, "R") && m->article && !*c.argument) {
        read_id(s, m->article);
    } else if (wwiv_key(c, "A") && m->article && !*c.argument && board_feature_enabled("mail") &&
               *u->author) {
        mmm_mail_begin(s, u->author);
    } else if (wwiv_key(c, "P") && !*c.argument) {
        post(s, 0);
    } else if (wwiv_key(c, "REPLY") && m->article && !*c.argument) {
        post(s, m->article);
    } else if (wwiv_key(c, "?")) {
        wwiv_menu(s, 1);
    } else {
        mmm_bad_service_command(s);
    }
}

static void await_body_output(Session *s) {
    if (!session_core_live(&s->core) || !s->core.user) {
        return;
    }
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
    if (more > 0) {
        u->question = WWIV_PAGE_MORE;
    } else {
        u->question = WWIV_NO_QUESTION;
        u->page_offset = 0;
        OPENSSL_cleanse(u->article_page, sizeof(u->article_page));
        await_body_output(s);
    }
    OPENSSL_cleanse(out, sizeof(out));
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
    } else {
        mmm_bad_service_command(s);
    }
}

int wwiv_reader_command(Session *s, WwivCommand c) {
    WwivUi *u = wwiv_state(s);
    uint32_t id;
    if (wwiv_key(c, "N") && !*c.argument) {
        scan(s, WWIV_SCAN_ALL);
    } else if (wwiv_key(c, "Q") && !*c.argument) {
        scan(s, WWIV_SCAN_BOARD);
    } else if (wwiv_key(c, "S") || wwiv_key(c, "ST")) {
        u->reading = u->title_list = 0;
        u->common.screen = INDEX_SCREEN;
        reset_position(u);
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

void wwiv_reader_answer(Session *s, WwivCommand c, const char *line) {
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
    u->question = WWIV_NO_QUESTION;
    if (wwiv_key(c, "Q") && !*c.argument) {
        wwiv_home(s);
    } else {
        search(s, line);
    }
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
                                   rows, p->count)) {
        session_display_unavailable(s);
    }
}

void wwiv_scan_targets(Session *s, const MmmScanList *list) {
    WwivUi *u = wwiv_state(s);
    if (u->scan_selected) {
        if (!mmm_scan_copy_ids(u->scan_boards, u->scan_count, list, &u->scan_count)) {
            mmm_bad_service_command(s);
            return;
        }
        u->scan_selected = 0;
        u->scan_custom = list->custom;
        if (u->scan_custom) {
            scan_next_board(s);
        } else {
            mmm_submit_board_page(s, 0, 0, 1, JOB_WWIV_SCAN_BOARDS);
        }
        return;
    }
    if (!list->custom) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_WWIV_SCAN_ALL, NULL);
        return;
    }
    session_display_scan_rows(s, DISPLAY_SCAN_BOARD_TARGET, list, SCAN_ROWS_WRAPPED);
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

static int failed_read(Session *s, MmmJob job) {
    const WwivUi *u = wwiv_view(s);
    switch (job) {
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
    case JOB_WWIV_TITLES:
        break;
    default:
        return 0;
    }
    return 1;
}

static void scan_boards_result(Session *s, const ArticleBoardsPage *list) {
    WwivUi *u = wwiv_state(s);
    u->scan_count = u->scan_index = 0;
    u->scan_page_next = list->next;
    for (unsigned i = 0; i < list->count; i++) {
        u->scan_boards[u->scan_count++] = list->rows[i].id;
    }
    scan_next_board(s);
}

int wwiv_reader_result(Session *s, MmmJob job, SessionResultView result) {
    if (result.status != SESSION_RESULT_OK) {
        return failed_read(s, job);
    }
    const OperationPage *p = result.page;
    switch (job) {
    case JOB_WWIV_SCAN_BOARDS:
        if (p && p->kind == OPERATION_PAGE_BOARDS) {
            scan_boards_result(s, &p->data.boards);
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
    case JOB_WWIV_SEEN:
        break;
    default:
        return 0;
    }
    return 1;
}
