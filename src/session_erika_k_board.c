#include "session_erika_k.h"
#include "terminal_pager.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

static int key(ErikaCommand c, const char *word) {
    return !strcmp(c.key, word);
}

void erika_stop(Session *s) {
    ErikaUi *u = erika_state(s);
    if (u->prompt == ERIKA_BODY_MORE || u->prompt == ERIKA_THREAD_MORE) {
        u->prompt = ERIKA_IDLE;
    }
    u->advance = ERIKA_ADVANCE_NONE;
    u->reading = ERIKA_READING_NONE;
    u->delivered_id = u->thread_id = 0;
    u->body_offset = 0;
    OPENSSL_cleanse(u->body, sizeof(u->body));
}

int erika_board_map(const Session *s) {
    return erika_view(s)->map;
}

int erika_keep_board(const Session *s) {
    return erika_view(s)->shared.job == JOB_ERIKA_BODY;
}

static int thread_job(MmmJob job) {
    return job == JOB_ERIKA_APPEND_PAGE || job == JOB_ERIKA_BODY || job == JOB_ERIKA_SEEN;
}

int erika_automatic(const Session *s) {
    const ErikaUi *u = erika_view(s);
    return u->advance != ERIKA_ADVANCE_NONE ||
           (u->reading != ERIKA_READING_NONE && u->prompt == ERIKA_IDLE &&
            thread_job(u->shared.job));
}

static void forum_root(Session *s, int map) {
    ErikaUi *u = erika_state(s);
    erika_stop(s);
    u->map = map;
    mmm_ui_root_boards(s);
}

void erika_board_ready(Session *s) {
    MmmUi *m = mmm_state(s);
    erika_stop(s);
    const DisplayListRow row = {.id = s->core.board, .title = m->board_title};
    session_display_wrapped_menu(s, DISPLAY_ERIKA_BOARD_SELECTED, &(DisplayMenuView){.row = &row});
    erika_menu(s, 1);
}

static void index_page(Session *s, uint32_t board, uint32_t cursor, int unread, MmmJob job) {
    OperationRequest *q = mmm_request(s, 'O');
    if (q) {
        q->board = board;
        q->role_board = s->core.board;
        q->number = cursor;
        q->notes_unread = unread;
        mmm_submit(s, q, job);
    }
}

static void show_index(Session *s, int unread, uint32_t cursor) {
    ErikaUi *u = erika_state(s);
    erika_stop(s);
    u->unread = unread;
    u->index_next = 0;
    u->shared.screen = INDEX_SCREEN;
    index_page(s, s->core.board, cursor, unread, JOB_ERIKA_INDEX);
}

static void render_index(Session *s, const ArticleNotesPage *page) {
    ErikaUi *u = erika_state(s);
    u->index_next = page->next;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    char dates[DISPLAY_LIST_MAX][32];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleNoteRow *row = &page->rows[i];
        rows[i] = (DisplayListRow){.article = &row->summary,
                                   .replies = row->replies,
                                   .author = row->summary.author,
                                   .date = erika_date(row->summary.created, dates[i]),
                                   .unread = page->unread_known && row->unread};
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS,
                                   (DisplayListView){.unread_only = u->unread}, rows,
                                   page->count)) {
        session_display_unavailable(s);
    }
    erika_menu(s, 1);
}

static void append_page(Session *s, uint32_t cursor) {
    ErikaUi *u = erika_state(s);
    OperationRequest *q = mmm_request(s, BOARD_ERIKA);
    if (q) {
        q->action = ERIKA_APPEND_PAGE;
        q->board = u->thread_board;
        q->role_board = s->core.board;
        q->number = u->thread_id;
        q->cursor = cursor;
        if (mmm_submit(s, q, JOB_ERIKA_APPEND_PAGE)) {
            return;
        }
    }
    erika_stop(s);
}

static void read_thread(Session *s, uint32_t board, uint32_t id, uint32_t cursor,
                        ErikaReading mode) {
    ErikaUi *u = erika_state(s);
    u->thread_board = board;
    u->thread_id = id;
    u->thread_next = 0;
    u->thread_at = u->thread_count = 0;
    u->thread_displayed = 0;
    u->reading = mode;
    u->shared.screen = OPEN_SCREEN;
    append_page(s, cursor);
}

static void finished_thread(Session *s) {
    ErikaUi *u = erika_state(s);
    u->advance = ERIKA_ADVANCE_NONE;
    if (u->reading == ERIKA_READING_SCAN) {
        u->prompt = ERIKA_THREAD_MORE;
        DisplayMenuView view = {.reading = {.touring = 1, .body = u->thread_displayed}};
        session_display_menu_or_notice(s, DISPLAY_APPEND_END, &view);
    } else {
        if (!u->thread_displayed) {
            erika_stop(s);
            session_display_menu_or_notice(s, DISPLAY_APPEND_END, NULL);
            return;
        }
        u->reading = ERIKA_READING_NONE;
        session_display_menu_or_notice(s, DISPLAY_APPEND_END,
                                       &(DisplayMenuView){.reading = {.body = 1}});
    }
}

static void next_body(Session *s) {
    ErikaUi *u = erika_state(s);
    if (u->thread_at == u->thread_count) {
        if (u->thread_next) {
            u->prompt = ERIKA_THREAD_MORE;
        } else {
            finished_thread(s);
        }
        return;
    }
    OperationRequest *q = mmm_scan_article_request(s, u->thread_board);
    if (q) {
        q->number = u->thread_rows[u->thread_at++];
        if (mmm_submit(s, q, JOB_ERIKA_BODY)) {
            return;
        }
    }
    erika_stop(s);
}

static void render_body_page(Session *s) {
    ErikaUi *u = erika_state(s);
    char text[CONTENT_BODY + 3];
    int more = terminal_pager_render(u->body, &u->body_offset, s->connection.columns,
                                     s->connection.rows, text, sizeof(text));
    session_impl_queue_text(s, text);
    OPENSSL_cleanse(text, sizeof(text));
    if (more > 0) {
        u->prompt = ERIKA_BODY_MORE;
    } else {
        OPENSSL_cleanse(u->body, sizeof(u->body));
        u->body_offset = 0;
        u->prompt = ERIKA_IDLE;
        u->advance = ERIKA_ADVANCE_SEEN;
    }
}

static void render_body(Session *s, const OperationContent *item, const char *body) {
    ErikaUi *u = erika_state(s);
    char date[32];
    ArticleSummary article = {.id = item->id, .board = item->board, .parent = item->parent};
    DisplayListRow row = {.article = &article,
                          .title = item->title,
                          .author = item->author,
                          .date = erika_date(item->at, date),
                          .append = item->id != u->thread_id};
    session_display_menu_or_notice(s, DISPLAY_APPEND_HEADING, &(DisplayMenuView){.row = &row});
    u->delivered_id = item->id;
    u->thread_displayed = 1;
    if (u->shared.pager) {
        snprintf(u->body, sizeof(u->body), "%s\r\n", body);
        u->body_offset = 0;
        render_body_page(s);
    } else {
        session_impl_queue_text(s, body);
        session_impl_queue_text(s, "\r\n");
        u->advance = ERIKA_ADVANCE_SEEN;
    }
}

void erika_tick(Session *s) {
    ErikaUi *u = erika_state(s);
    if (u->restore_settings) {
        erika_restore_settings(s);
    }
    if (!u->advance || s->core.pending || s->core.closing || !s->core.active ||
        !session_output_drained(s)) {
        return;
    }
    ErikaAdvance advance = u->advance;
    u->advance = ERIKA_ADVANCE_NONE;
    if (advance == ERIKA_ADVANCE_SEEN && s->core.user) {
        const MmmReadReceipt receipt = {
            .board = u->thread_board, .article = u->delivered_id, .role_board = s->core.board};
        if (mmm_submit(s, mmm_seen_request(s, receipt), JOB_ERIKA_SEEN)) {
            return;
        }
        erika_stop(s);
    } else {
        next_body(s);
    }
    mmm_prompt(s);
}

static int scan_option(Session *s, ErikaCoreAction action, char *arg) {
    OperationRequest *q = mmm_request(s, BOARD_ERIKA);
    if (!q) {
        return 0;
    }
    q->action = action;
    if (action == ERIKA_SCAN_SAVE && strcmp(arg, "ALL") && strcmp(arg, "all")) {
        ErikaCommand part = erika_k_command(arg);
        while (*part.key) {
            MmmScanTargets *list = &q->mmm_scanlist;
            uint32_t board;
            if (list->count == MMM_SCAN_MAX || !erika_k_number(part.key, &board) || !board) {
                return 0;
            }
            list->targets[list->count++] = (MmmBoardTarget){.board = board};
            part = erika_k_command(part.argument);
        }
        if (!q->mmm_scanlist.count) {
            return 0;
        }
    }
    return mmm_submit(s, q, JOB_ERIKA_SETTINGS);
}

static void scan_continue(Session *s) {
    ErikaUi *u = erika_state(s);
    if (u->scan_at < u->scan_count) {
        index_page(s, u->scan_boards[u->scan_at], u->scan_index_next, 1, JOB_ERIKA_SCAN_INDEX);
    } else if (u->scan_catalog_next) {
        uint32_t cursor = u->scan_catalog_next == UINT32_MAX ? 0 : u->scan_catalog_next;
        if (!mmm_submit_board_page(s, 0, cursor, 1, JOB_ERIKA_SCAN_BOARDS)) {
            erika_stop(s);
        }
    } else {
        erika_stop(s);
        u->shared.screen = MAIN_SCREEN;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_SCAN_COMPLETE, NULL);
    }
}

/* A nonzero cursor stays on this board. A zero cursor consumes it. */
static void resume_scan(Session *s, uint32_t cursor) {
    ErikaUi *u = erika_state(s);
    u->scan_index_next = cursor;
    if (!cursor) {
        u->scan_at++;
    }
    scan_continue(s);
}

static void resume_reading(Session *s) {
    ErikaUi *u = erika_state(s);
    if (u->prompt == ERIKA_BODY_MORE) {
        render_body_page(s);
        return;
    }
    u->prompt = ERIKA_IDLE;
    if (u->thread_next) {
        append_page(s, u->thread_next);
    } else {
        resume_scan(s, u->scan_index_next);
    }
}

int erika_bookmark_line(Session *s, ErikaCommand c) {
    ErikaUi *u = erika_state(s);
    if (u->prompt != ERIKA_BODY_MORE && u->prompt != ERIKA_THREAD_MORE) {
        return 0;
    }
    if ((key(c, "Q") || key(c, "Z") || key(c, "/")) && !*c.argument) {
        erika_stop(s);
        u->shared.screen = key(c, "/") ? MAIN_SCREEN : BOARD_SCREEN;
        erika_menu(s, 1);
    } else if (!*c.key || (key(c, "MORE") && !*c.argument)) {
        resume_reading(s);
    } else {
        mmm_bad_service_command(s);
    }
    return 1;
}

static void forum_parent(Session *s) {
    ErikaUi *u = erika_state(s);
    MmmUi *m = &u->shared;
    if (mmm_pop_board_parent(m)) {
        mmm_ui_boards(s, 0);
    } else if (m->parent) {
        forum_root(s, u->map);
    } else {
        m->screen = MAIN_SCREEN;
        erika_menu(s, 1);
    }
}

static int forum_command(Session *s, ErikaCommand c) {
    const MmmUi *m = mmm_view(s);
    if (m->screen == NOTES_SCREEN && !*c.key) {
        forum_parent(s);
    } else if (*c.argument) {
        if (!key(c, "BJ")) {
            return 0;
        }
        mmm_ui_enter_board(s, c.argument, OPEN_BOARD_MENU);
    } else if (key(c, "BM") || key(c, "MA")) {
        forum_root(s, key(c, "MA"));
    } else if (key(c, "SUB") && m->board_has_children && m->screen != NOTES_SCREEN) {
        mmm_ui_subboards(s, s->core.board);
    } else if (m->screen == NOTES_SCREEN && key(c, "MORE") && m->next) {
        mmm_ui_boards(s, m->next);
    } else if (key(c, "UP") && m->screen != MAIN_SCREEN) {
        erika_stop(s);
        mmm_ui_boards(s, 0);
    } else {
        return 0;
    }
    return 1;
}

static void unread_index(Session *s) {
    if (!s->core.user) {
        mmm_bad_service_command(s);
        return;
    }
    show_index(s, 1, 0);
}

static void read_selected_thread(Session *s, uint32_t id, uint32_t cursor) {
    erika_stop(s);
    read_thread(s, s->core.board, id, cursor, ERIKA_READING_ONE);
}

/* The index uses persistent IDs. Only the forum uses a displayed row number. */
static int board_number(Session *s, uint32_t id) {
    const MmmUi *m = mmm_view(s);
    if (!id && (m->screen == NOTES_SCREEN || m->screen == BOARD_SCREEN)) {
        unread_index(s);
    } else if (m->screen == NOTES_SCREEN && id && id <= m->row_count) {
        char board[16];
        snprintf(board, sizeof(board), "%u", m->rows[id - 1]);
        mmm_ui_enter_board(s, board, OPEN_BOARD_MENU);
    } else if (m->screen == INDEX_SCREEN && id) {
        read_selected_thread(s, id, 0);
    } else {
        return 0;
    }
    return 1;
}

/* Validate both fields before discarding a paused read. */
static void read_command(Session *s, char *argument) {
    if (!*argument) {
        show_index(s, 0, 0);
        return;
    }
    ErikaCommand part = erika_k_command(argument);
    uint32_t id, cursor = 0;
    if (!erika_k_number(part.key, &id) || !id ||
        (*part.argument && !erika_k_number(part.argument, &cursor))) {
        mmm_bad_service_command(s);
        return;
    }
    read_selected_thread(s, id, cursor);
}

int erika_board_line(Session *s, ErikaCommand c) {
    ErikaUi *u = erika_state(s);
    const MmmUi *m = &u->shared;
    uint32_t id = 0;
    int noarg = !*c.argument;
    if (noarg && erika_k_number(c.key, &id)) {
        return board_number(s, id);
    }
    if (forum_command(s, c)) {
        return 1;
    }
    if (key(c, "T") && noarg) {
        unread_index(s);
    } else if (key(c, "BX") && (noarg || erika_k_number(c.argument, &id))) {
        show_index(s, 0, id);
    } else if (key(c, "MORE") && noarg && m->screen == INDEX_SCREEN && u->index_next) {
        show_index(s, u->unread, u->index_next);
    } else if (key(c, "BR")) {
        read_command(s, c.argument);
    } else if (key(c, "BW") && noarg) {
        mmm_ui_prepare_post(s, 0);
    } else if ((key(c, "APPEND") || key(c, "REPLY")) && noarg && m->screen == OPEN_SCREEN &&
               u->thread_id && u->thread_board == s->core.board) {
        mmm_ui_prepare_post(s, u->thread_id);
    } else if (key(c, "BKILL")) {
        return erika_prompt_deletion(u, ERIKA_DELETE_ARTICLE, c.argument);
    } else if ((key(c, "A") && noarg && m->screen == MAIN_SCREEN) || key(c, "ASET")) {
        u->scan_setting = key(c, "ASET");
        if (!s->core.user ||
            !scan_option(s, noarg ? ERIKA_SCAN_LOAD : ERIKA_SCAN_SAVE, c.argument)) {
            mmm_bad_service_command(s);
        }
    } else {
        return 0;
    }
    return 1;
}

static void scan_settings(Session *s, const MmmScanList *list) {
    ErikaUi *u = erika_state(s);
    if (u->scan_setting) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_SCAN_ORDER, NULL);
        if (!list->custom) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_SCAN_ALL, NULL);
        }
        session_display_scan_rows(s, DISPLAY_ERIKA_SCAN_ROW, list, SCAN_ROWS_WRAPPED);
    } else {
        if (!mmm_scan_copy_ids(u->scan_boards, 0, list, &u->scan_count)) {
            mmm_bad_service_command(s);
            return;
        }
        u->scan_at = u->scan_index_next = 0;
        u->scan_catalog_next = list->custom ? 0 : UINT32_MAX;
        scan_continue(s);
    }
}

static void scan_catalog(Session *s, const ArticleBoardsPage *boards) {
    ErikaUi *u = erika_state(s);
    u->scan_count = u->scan_at = u->scan_index_next = 0;
    u->scan_catalog_next = boards->next;
    for (unsigned i = 0; i < boards->count; i++) {
        if (boards->rows[i].unread_known && boards->rows[i].unread) {
            u->scan_boards[u->scan_count++] = boards->rows[i].id;
        }
    }
    scan_continue(s);
}

static void scan_notes(Session *s, const ArticleNotesPage *notes) {
    if (!notes->count) {
        resume_scan(s, notes->next);
        return;
    }
    ErikaUi *u = erika_state(s);
    uint32_t id = notes->rows[0].summary.id;
    u->scan_index_next = (notes->count > 1 || notes->next) ? id + 1 : 0;
    read_thread(s, u->scan_boards[u->scan_at], id, 0, ERIKA_READING_SCAN);
}

static void receive_append_page(Session *s, const ArticlePage *articles) {
    ErikaUi *u = erika_state(s);
    u->thread_at = 0;
    u->thread_count = articles->count;
    u->thread_next = articles->next;
    for (unsigned i = 0; i < u->thread_count; i++) {
        u->thread_rows[i] = articles->rows[i].id;
    }
    if (u->thread_count) {
        u->advance = ERIKA_ADVANCE_BODY;
    } else if (u->thread_next) {
        append_page(s, u->thread_next);
    } else {
        finished_thread(s);
    }
}

static int thread_result(Session *s, MmmJob job, SessionResultView view) {
    ErikaUi *u = erika_state(s);
    const OperationPage *page = view.page;
    /* Once stopped, even a late failure belongs to the cancelled read. */
    if (u->reading == ERIKA_READING_NONE) {
        return 1;
    }
    if (view.status != SESSION_RESULT_OK) {
        erika_stop(s);
        return 0;
    }
    switch (job) {
    case JOB_ERIKA_APPEND_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            receive_append_page(s, &page->data.articles);
        }
        break;
    case JOB_ERIKA_BODY:
        if (view.content && view.content->state == ARTICLE_VISIBLE &&
            view.content->board == u->thread_board && view.content->root == u->thread_id &&
            view.body) {
            render_body(s, view.content, view.body);
        } else {
            erika_stop(s);
        }
        break;
    case JOB_ERIKA_SEEN:
        u->advance = ERIKA_ADVANCE_NEXT;
        break;
    default:
        return 0;
    }
    return 1;
}

int erika_board_result(Session *s, MmmJob job, const OperationResult *result,
                       SessionResultView view) {
    if (thread_job(job)) {
        return thread_result(s, job, view);
    }
    if (view.status != SESSION_RESULT_OK) {
        if (job == JOB_ERIKA_SCAN_INDEX) {
            resume_scan(s, 0);
            return 1;
        }
        if (job == JOB_ERIKA_SCAN_BOARDS) {
            erika_stop(s);
        }
        return 0;
    }
    const OperationPage *page = view.page;
    switch (job) {
    case JOB_ERIKA_SETTINGS:
        if (result->service_action == ERIKA_SCAN_LOAD && page &&
            page->kind == OPERATION_PAGE_MMM_SCANLIST) {
            scan_settings(s, &page->data.mmm_scanlist);
        } else if (result->service_action == ERIKA_SCAN_SAVE) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_ERIKA_SCAN_SAVED, NULL);
        } else {
            return 0;
        }
        break;
    case JOB_ERIKA_SCAN_BOARDS:
        if (page && page->kind == OPERATION_PAGE_BOARDS) {
            scan_catalog(s, &page->data.boards);
        }
        break;
    case JOB_ERIKA_SCAN_INDEX:
        if (page && page->kind == OPERATION_PAGE_NOTES) {
            scan_notes(s, &page->data.notes);
        }
        break;
    case JOB_ERIKA_INDEX:
        if (page && page->kind == OPERATION_PAGE_NOTES) {
            render_index(s, &page->data.notes);
        }
        break;
    default:
        return 0;
    }
    return 1;
}
