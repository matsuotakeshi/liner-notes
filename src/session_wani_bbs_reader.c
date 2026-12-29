/* WANI-BBS flat articles and multi-notes share a reader. Keep page
 * ordinals, return positions and the traversal window in the UI session. */
#include "session_wani_bbs.h"
#include "content_limits.h"
#include "mmm_input.h"
#include <string.h>

static WaniBrowseScope browse_scope(const WaniUi *u, WaniView target) {
    if (target == WANI_PAGES) {
        return WANI_BROWSE_PAGES;
    }
    if (u->mode == WANI_VIEW_MNOTES) {
        return WANI_BROWSE_ROOTS;
    }
    return u->unread ? WANI_BROWSE_NEWS : WANI_BROWSE_FLAT;
}

static void list_articles(Session *s, WaniView target, uint32_t cursor, int descending, int first) {
    WaniUi *u = wani(s);
    WaniBrowseScope scope = browse_scope(u, target);
    OperationRequest *q = mmm_scoped_request(s, BOARD_WANI, WANI_BROWSE, u->root, scope);
    if (!q) {
        return;
    }
    q->cursor = cursor;
    q->descending = descending;
    q->notes_unread = u->unread && !descending;
    q->since = u->since;
    q->until = u->unread ? u->until : 0;
    if (target == WANI_INDEX && u->mode == WANI_VIEW_MNOTES && *u->query) {
        strcpy(q->title, u->query);
    }
    if (mmm_submit(s, q, JOB_WANI_PAGE)) {
        if (target == WANI_PAGES && !cursor) {
            u->page_ordinal = 1;
        }
        u->view = target;
        u->descending = descending;
        u->read_first = first;
    }
}

/* Clear the unread filter without discarding a search or a range. */
static void list_full_index(Session *s) {
    wani(s)->unread = 0;
    list_articles(s, WANI_INDEX, 0, 0, 0);
}

static void open_article(Session *s, uint32_t id, uint32_t root, WaniView back) {
    WaniUi *u = wani(s);
    if (mmm_read_board_article(s, id, root, JOB_READ)) {
        u->back_from_read = back;
    }
}

static void remember_query(WaniUi *u, const char *term) {
    if (term != u->query) {
        strcpy(u->query, term);
    }
}

static void search_articles(Session *s, const char *term, uint32_t cursor) {
    WaniUi *u = wani(s);
    if (!*term || !mmm_ui_text_valid(term, 80)) {
        mmm_bad_service_command(s);
        return;
    }
    if (u->mode == WANI_VIEW_MNOTES) {
        remember_query(u, term);
        u->unread = 0;
        list_articles(s, WANI_INDEX, cursor, 0, 0);
        return;
    }
    MmmFindField field = MMM_FIND_TEXT;
    const char *query = term;
    if (*term == '@' && term[1] && strlen(term + 1) <= 32 && !strpbrk(term + 1, " \t")) {
        field = MMM_FIND_AUTHOR;
        query = term + 1;
    }
    if (mmm_find_board_articles(s, field, query, cursor, JOB_WANI_PAGE)) {
        remember_query(u, term);
        u->view = WANI_INDEX;
        u->read_first = 0;
        u->descending = 0;
    }
}

static int update_sequence(Session *s) {
    WaniUi *u = wani(s);
    if (!u->until) {
        return 0;
    }
    OperationRequest *q = mmm_sequence_request(s, BOARD_WANI, WANI_SEQUENCE_ADVANCE, u->until);
    if (!q) {
        return 0;
    }
    /* A built advance consumes this window even when the worker is busy. */
    u->until = 0;
    return mmm_submit(s, q, JOB_WANI_CONFIG);
}

static void next_target(Session *s) {
    WaniUi *u = wani(s);
    if (u->scan_at >= u->scan_count) {
        int advance = u->traversal && u->scan_mark;
        u->traversal = u->opening = u->unread = 0;
        u->common.screen = NOTES_SCREEN;
        if (advance) {
            update_sequence(s);
        }
        session_display_menu_or_notice(s, DISPLAY_WANI_TRAVERSAL_END, NULL);
        return;
    }
    u->opening = 1;
    mmm_ui_board_menu(s, u->scan[u->scan_at++]);
}

int wani_board_enter(Session *s) {
    return wani_request(s, WANI_VIEW_GET, s->core.board, 0, JOB_WANI_MODE);
}

int wani_start_scan(Session *s, char *args, int open_notes) {
    WaniScanInput scan;
    if (!wani_scan_input(args, open_notes, &scan) || !mmm_ui_text_valid(scan.targets, 80)) {
        return 0;
    }
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (!q) {
        return 1;
    }
    q->action = scan.subscribed ? WANI_SUBSCRIPTIONS : WANI_SCAN_TARGETS;
    strcpy(q->title, scan.targets);
    if (mmm_submit(s, q, JOB_WANI_SCAN)) {
        WaniUi *u = wani(s);
        u->scan_kind = scan.kind;
        u->traversal = 1;
        u->until = 0;
        /* Only an unrestricted scan other than index-only can advance the sequence. */
        u->scan_mark = !scan.subscribed && !*scan.targets && scan.kind != WANI_SCAN_INDEX;
    }
    return 1;
}

static void finish_read(Session *s, int update, int interrupt) {
    WaniUi *u = wani(s);
    WaniView previous = u->view;
    u->range_active = 0;
    u->query[0] = 0;
    u->view = WANI_HOME_BOARD;
    u->common.screen = BOARD_SCREEN;
    if (interrupt) {
        u->traversal = 0;
        u->opening = 0;
        u->unread = 0;
        if (update) {
            update_sequence(s);
        }
    } else if (u->traversal) {
        if (!update) {
            u->scan_mark = 0;
        }
        next_target(s);
    } else if (previous == WANI_HOME_BOARD) {
        mmm_ui_boards(s, 0);
    }
}

/* Clamp the displayed prefix and its MORE cursor together. Never rearrange
 * the authorized article page or treat an ordinal as an article ID. */
static void map_article_rows(WaniUi *u, const ArticlePage *page) {
    MmmUi *m = &u->common;
    u->row_count = 0;
    m->next = page->next;
    m->screen = INDEX_SCREEN;
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *article = &page->rows[i];
        if (u->range_active &&
            (u->descending ? article->id < u->range_end : article->id > u->range_end)) {
            m->next = 0;
            break;
        }
        u->row_ids[u->row_count++] = article->id;
    }
}

void wani_reader_page(Session *s, const ArticlePage *page) {
    WaniUi *u = wani(s);
    if (!page->count && page->next) {
        list_articles(s, u->view, page->next, u->descending, u->read_first);
        return;
    }
    if (!page->count && u->view == WANI_INDEX && u->traversal && u->unread) {
        if (u->scan_kind == WANI_SCAN_FALLBACK) {
            list_full_index(s);
        } else {
            next_target(s);
        }
        return;
    }
    if (u->read_first && u->view == WANI_PAGES && page->count) {
        u->row_count = 0;
        open_article(s, page->rows[0].id, u->root, WANI_PAGES);
        return;
    }
    map_article_rows(u, page);
    int continuation = u->read_first && !u->row_count && u->view == WANI_PAGES;
    wani_article_list(s, page, continuation);
    if (u->read_first && u->row_count) {
        open_article(s, u->row_ids[0], u->view == WANI_PAGES ? u->root : 0, u->view);
    } else if (continuation) {
        list_full_index(s);
    }
}

void wani_reader_mode(Session *s, uint32_t mode) {
    WaniUi *u = wani(s);
    u->mode = mode;
    u->view = WANI_HOME_BOARD;
    u->root = u->article = 0;
    u->row_count = 0;
    u->query[0] = 0;
    u->range_active = 0;
    u->unread = 0;
    if (!u->opening) {
        wani_menu(s, 1);
        return;
    }
    u->opening = 0;
    if ((u->scan_kind == WANI_SCAN_FLAT) != (u->mode == WANI_VIEW_FLAT)) {
        next_target(s);
        return;
    }
    u->unread = u->scan_kind != WANI_SCAN_INDEX;
    list_articles(s, WANI_INDEX, 0, 0, 0);
}

void wani_reader_window(Session *s, uint64_t since, uint64_t until) {
    WaniUi *u = wani(s);
    u->since = since;
    u->until = until;
    if (u->traversal) {
        next_target(s);
    } else {
        session_display_menu_or_notice(s, DISPLAY_WANI_SEQUENCE_POSITION,
                                       &(DisplayMenuView){.reading = {.sequence_at = since}});
    }
}

void wani_reader_scan(Session *s, const MmmScanList *list) {
    WaniUi *u = wani(s);
    if (!u->traversal) {
        session_display_scan_rows(s, DISPLAY_SUBSCRIPTION_ROW, list, SCAN_ROWS_MENU);
        return;
    }
    if (!mmm_scan_copy_ids(u->scan, 0, list, &u->scan_count)) {
        mmm_bad_service_command(s);
        return;
    }
    u->scan_at = 0;
    wani_request(s, WANI_SEQUENCE_GET, 0, 0, JOB_WANI_WINDOW);
}

/* A body keeps the numbering of the list from which it was opened. */
static WaniView active_list(const WaniUi *u) {
    if (u->view == WANI_PAGES || (u->view == WANI_ARTICLE && u->back_from_read == WANI_PAGES)) {
        return WANI_PAGES;
    }
    return WANI_INDEX;
}

static void select_article(Session *s, WaniView target, uint32_t number) {
    const WaniUi *u = wani_view(s);
    if (target == WANI_INDEX) {
        open_article(s, number, u->mode == WANI_VIEW_MNOTES ? number : 0, target);
        return;
    }
    if (number < u->page_ordinal || number - u->page_ordinal >= u->row_count) {
        mmm_bad_service_command(s);
        return;
    }
    open_article(s, u->row_ids[number - u->page_ordinal], u->root, target);
}

static void more_articles(Session *s, WaniView target) {
    WaniUi *u = wani(s);
    uint32_t next = u->common.next;
    if (!next) {
        session_display_menu_or_notice(s, DISPLAY_WANI_INDEX_END, NULL);
        return;
    }
    if (*u->query && u->mode == WANI_VIEW_FLAT) {
        search_articles(s, u->query, next);
        return;
    }
    if (target == WANI_PAGES) {
        u->page_ordinal += u->row_count;
    }
    list_articles(s, target, next, u->descending, 0);
}

/* Enter and B move relative to the body. The = and * keys start at an edge. */
static void step_article(Session *s, WaniView target, char key) {
    WaniUi *u = wani(s);
    int down = key == '*' || key == 'B';
    uint32_t cursor = 0;
    if (!key || key == 'B') {
        if (down && u->article <= 1) {
            mmm_bad_service_command(s);
            return;
        }
        if (u->mode == WANI_VIEW_MNOTES && !u->parent) {
            /* At a cover, B retains the unread filter; Enter opens the first page. */
            if (down) {
                list_articles(s, WANI_INDEX, 0, 0, 0);
            } else {
                u->unread = 0;
                list_articles(s, WANI_PAGES, 0, 0, 1);
            }
            return;
        }
        cursor = down ? u->article - 1 : u->article + 1;
    }
    u->unread = 0;
    u->query[0] = 0;
    list_articles(s, target, cursor, down, u->view == WANI_ARTICLE || u->mode == WANI_VIEW_FLAT);
}

/* Resolve a single number before trying a range or restarting the list. */
static int list_command(Session *s, WaniView target, const char *word, const char *arg) {
    WaniUi *u = wani(s);
    int is_read = wani_equal(word, "r");
    int is_list = wani_equal(word, "l");
    uint32_t number;
    if (mmm_number(word, &number) || ((is_read || is_list) && mmm_number(arg, &number))) {
        select_article(s, target, number);
        return 1;
    }
    uint32_t first;
    uint32_t last;
    if (is_list && *arg && target == WANI_INDEX &&
        wani_range(arg, u->article, CONTENT_ID_MAX, &first, &last)) {
        u->range_active = 1;
        u->range_end = last;
        u->unread = 0;
        list_articles(s, WANI_INDEX, first, first > last, 0);
        return 1;
    }
    if (is_list || is_read || wani_equal(word, "dir")) {
        u->query[0] = 0;
        u->unread = 0;
        u->range_active = 0;
        list_articles(s, target, 0, 0, is_read && u->mode == WANI_VIEW_FLAT);
        return 1;
    }
    return 0;
}

static int reading_command(Session *s, const char *word, const char *arg) {
    WaniUi *u = wani(s);
    WaniView target = active_list(u);
    if (list_command(s, target, word, arg)) {
        return 1;
    }
    if (wani_equal(word, "more")) {
        more_articles(s, target);
        return 1;
    }
    if ((!strcmp(word, ".") || !strcmp(word, "X")) && u->view == WANI_ARTICLE) {
        open_article(s, u->article, target == WANI_PAGES ? u->root : 0, u->back_from_read);
        return 1;
    }
    if (wani_equal(word, "i") && u->mode == WANI_VIEW_MNOTES) {
        list_full_index(s);
        return 1;
    }
    if (!strcmp(word, "=") || !strcmp(word, "*") ||
        (u->view == WANI_ARTICLE && (!*word || !strcmp(word, "B")))) {
        step_article(s, target, *word);
        return 1;
    }
    return 0;
}

static void change_article(Session *s, int remove, const char *arg) {
    const WaniUi *u = wani_view(s);
    uint32_t id = u->view == WANI_ARTICLE ? u->article : 0;
    /* The original ID field accepts at most eleven digits, including
     * leading zeroes. Otherwise the entire argument belongs to this article. */
    enum { WANI_CHANGE_ID_DIGITS = 11 };
    if (strcspn(arg, " \t") <= WANI_CHANGE_ID_DIGITS) {
        const char *tail = mmm_number_tail(arg, MMM_FIELD_NUMBER, &id);
        if (tail) {
            arg = tail;
        }
    }
    if (!id || (remove ? strcmp(arg, "confirm") : !*arg || !mmm_ui_text_valid(arg, BOARD_TITLE))) {
        session_display_menu_or_notice(s, DISPLAY_WANI_CHANGE_USAGE, NULL);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_WANI);
    if (q) {
        q->action = remove ? WANI_WITHDRAW : WANI_RETITLE;
        q->number = id;
        q->cursor = 1;
        if (!remove) {
            strcpy(q->title, arg);
        }
        mmm_submit(s, q, JOB_NOTE_CHANGE);
    }
}

static void compose_article(Session *s, int new_post) {
    WaniUi *u = wani(s);
    uint32_t parent = 0;
    if (u->view == WANI_ARTICLE && !new_post) {
        parent = u->mode == WANI_VIEW_MNOTES ? u->root : u->article;
    }
    u->returning = parent != 0;
    if (u->returning) {
        wani_reply_heading(s);
    }
    mmm_ui_prepare_post(s, parent);
}

/* Case selects whether to advance the sequence. Only Z/z stop the scan. */
static int reading_exit(Session *s, const char *word) {
    const WaniUi *u = wani_view(s);
    if (!word[0] || word[1]) {
        return 0;
    }
    switch (word[0]) {
    case 'Q':
    case 'q':
        if (u->view == WANI_ARTICLE && u->mode == WANI_VIEW_MNOTES) {
            list_full_index(s);
        } else {
            finish_read(s, word[0] == 'Q', 0);
        }
        return 1;
    case 'Z':
    case 'z':
        finish_read(s, word[0] == 'z', 1);
        return 1;
    case '!':
        if (u->mode != WANI_VIEW_MNOTES) {
            return 0;
        }
        finish_read(s, 1, 0);
        return 1;
    default:
        return 0;
    }
}

/* Uppercase S saves an article in body view, but subscribes at the index. */
static int subscription_command(Session *s, const WaniUi *u, const char *word) {
    if (u->mode != WANI_VIEW_MNOTES) {
        return 0;
    }
    if (!strcmp(word, "S") && u->view != WANI_ARTICLE) {
        wani_request(s, WANI_SUBSCRIBE, s->core.board, 0, JOB_WANI_CONFIG);
        return 1;
    }
    if (!strcmp(word, "U")) {
        wani_request(s, WANI_UNSUBSCRIBE, s->core.board, 0, JOB_WANI_CONFIG);
        return 1;
    }
    return 0;
}

static int article_command(Session *s, const char *word, char *arg) {
    if (!strcmp(word, "D") || !strcmp(word, "e") || !strcmp(word, "E")) {
        change_article(s, *word == 'D', arg);
        return 1;
    }
    if (wani_equal(word, "w") || wani_equal(word, "post")) {
        compose_article(s, wani_equal(word, "post"));
        return 1;
    }
    if (wani_equal(word, "f") || wani_equal(word, "find")) {
        search_articles(s, arg, 0);
        return 1;
    }
    return 0;
}

void wani_board_key(Session *s, const char *word, char *arg) {
    WaniUi *u = wani(s);
    int body = u->view == WANI_ARTICLE;
    if (subscription_command(s, u, word) || reading_exit(s, word)) {
        return;
    }
    if (!strcmp(word, ".") && u->mode == WANI_VIEW_MNOTES && body && !u->parent) {
        u->unread = 0;
        list_articles(s, WANI_PAGES, 0, 0, 0);
        return;
    }
    if ((!strcmp(word, "R") && body && *u->author) || !strcmp(word, "M")) {
        wani_open_mail(s, *word == 'R' ? u->author : arg);
        return;
    }
    if (reading_command(s, word, arg) || article_command(s, word, arg)) {
        return;
    }
    if (!strcmp(word, "S") && body) {
        wani_save_personal(s, u->article, 0);
        return;
    }
    if (!strcmp(word, "P") && body && *u->author) {
        mmm_profile(s, u->author);
        return;
    }
    if (wani_equal(word, "b")) {
        mmm_ui_subboards(s, s->core.board);
        return;
    }
    mmm_bad_service_command(s);
}
