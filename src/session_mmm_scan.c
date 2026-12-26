/* MMM-family scan requests, continuation and projected results. The worker
 * owns visibility, article reads and persistence of individual receipts. */
#include "session_mmm_internal.h"
#include <string.h>

OperationRequest *mmm_sequence_request(Session *s, char op, int action, uint64_t until) {
    OperationRequest *q = mmm_scoped_request(s, op, action, 0, 0);
    if (q) {
        q->until = until;
    }
    return q;
}

int mmm_start_new_scan(Session *s, int continuous) {
    OperationRequest *q = mmm_scoped_request(s, BOARD_NOTE_VIEW, 'C', 0, 1);
    if (!mmm_submit(s, q, JOB_NEW_BEGIN)) {
        return 0;
    }
    MmmUi *m = mmm_state(s);
    m->continuous = continuous;
    m->stream_paused = m->stream_is_board = 0;
    return 1;
}

/* Match board_traversal.c: the skip flag occupies scope for ordered
 * news and number for filtered news. Only the latter overrides q->board. */
OperationRequest *mmm_news_request(Session *s, MmmNewsMode mode, MmmNewsPage page) {
    OperationRequest *q;
    if (mode == MMM_ORDERED_NEWS) {
        q = mmm_scoped_request(s, BOARD_NOTE_VIEW, 'S', page.board, page.skip_denied);
    } else {
        q = mmm_scoped_request(s, BOARD_NOTE_VIEW, 'n', page.skip_denied, page.scope);
        if (q) {
            q->board = page.board;
        }
    }
    if (q) {
        q->cursor = page.cursor;
        q->since = page.since;
        q->until = page.until;
        q->notes_unread = page.unread;
        q->descending = page.descending;
    }
    return q;
}

static void request_news_page(Session *s, uint32_t cursor, uint32_t board, int skip, MmmJob job) {
    const MmmUi *m = mmm_view(s);
    const MmmNewsPage page = {
        .board = board,
        .cursor = cursor,
        .since = m->new_since,
        .until = m->new_until,
        .unread = m->stream_is_board && !m->stream_all && job == JOB_NEW_PAGE,
        .skip_denied = skip,
    };
    mmm_submit(s, mmm_news_request(s, MMM_ORDERED_NEWS, page), job);
}

void mmm_new_page(Session *s, uint32_t cursor) {
    const MmmUi *m = mmm_view(s);
    if (m->stream_is_board) {
        request_news_page(s, cursor, m->open_board, 0, JOB_NEW_PAGE);
        return;
    }
    MmmScanSelection page = mmm_scan_select(&m->scan, m->continuous || m->stream_paused);
    if (page.target == MMM_TARGET_EMPTY) {
        ArticlePage empty = {0};
        mmm_render_news(s, &empty);
        return;
    }
    if (page.target == MMM_TARGET_INDEX) {
        OperationRequest *q = mmm_scoped_request(s, BOARD_NOTE_VIEW, 0, 0, 1);
        if (q) {
            q->board = page.board;
            q->cursor = cursor;
            mmm_submit(s, q, JOB_NEW_PAGE);
        }
        return;
    }
    request_news_page(s, cursor, page.board, page.target == MMM_TARGET_NEWS, JOB_NEW_PAGE);
}

static void mmm_open_page(Session *s, uint32_t cursor) {
    request_news_page(s, cursor, mmm_view(s)->open_board, 0, JOB_OPEN_PAGE);
}

static void resume_stream(MmmUi *m) {
    m->stream_paused = 0;
    m->continuous = 1;
}

/* Line mode accepts only a bare lowercase c. Key mode has its own vocabulary. */
int mmm_scan_command(Session *s, const char *name, const char *arg) {
    MmmUi *m = mmm_state(s);
    uint32_t id;
    if (!strcmp(name, "c") && !*arg && m->stream_paused) {
        resume_stream(m);
    } else if (!strcmp(name, "more") && m->service_next) {
        mmm_new_page(s, m->service_next);
    } else if (!*arg && mmm_number(name, &id) && id <= m->row_count) {
        mmm_read_global_article(s, m->rows[id - 1], JOB_NEW_READ);
    } else {
        return 0;
    }
    return 1;
}

/* KTBBS asks whether to continue. MMM and MASH use the reader's pause
 * commands. Neither path may advance the cursor or acknowledge an article. */
void mmm_stream_input(Session *s, unsigned char ch, int ktbbs) {
    MmmUi *m = mmm_state(s);
    MmmStreamAction action = mmm_stream_key(ch, ktbbs, m->continuous, m->stream_paused);
    if (action == MMM_STREAM_PAUSE) {
        mmm_stream_pause(s);
    } else if (action == MMM_STREAM_RESUME) {
        resume_stream(m);
    } else if (action == MMM_STREAM_QUIT) {
        m->stream_paused = 0;
        if (!ktbbs) {
            m->stream_is_board = 0;
            m->topics = 0;
        }
        m->screen = MAIN_SCREEN;
        mmm_menu(s, !ktbbs);
    }
    mmm_prompt(s);
}

void mmm_stream_pause(Session *s) {
    MmmUi *m = mmm_state(s);
    if (!m->continuous) {
        return;
    }
    m->continuous = 0;
    m->stream_paused = 1;
    if (!ktbbs_active(s)) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_PAUSED, NULL);
    }
}

void mmm_stream_step(Session *s) {
    MmmUi *m = mmm_state(s);
    if (m->stream_seen) {
        const MmmReadReceipt receipt = {.board = m->stream_seen_board, .article = m->stream_seen};
        if (!mmm_submit(s, mmm_seen_request(s, receipt), JOB_STREAM_SEEN)) {
            mmm_stream_pause(s);
        }
        return;
    }
    if (!m->continuous) {
        return;
    }
    if (m->stream_at < m->row_count) {
        if (mmm_read_global_article(s, m->rows[m->stream_at], JOB_STREAM_READ)) {
            m->stream_at++;
            return;
        }
        mmm_stream_pause(s);
    } else if (m->stream_next) {
        mmm_new_page(s, m->stream_next);
    } else if (!m->stream_is_board && mmm_scan_advance(&m->scan)) {
        mmm_new_page(s, 0);
    } else {
        m->continuous = m->stream_is_board = m->topics = 0;
        m->screen = MAIN_SCREEN;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_FINISHED, NULL);
        mmm_prompt(s);
    }
}

static void render_scanlist(Session *s, const MmmScanList *list) {
    if (!list->custom) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_DEFAULT, NULL);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_PERSONAL, NULL);
    if (!list->count) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_EMPTY, NULL);
    }
    session_display_scan_rows(s, DISPLAY_PERSONAL_SCAN_ROW, list, SCAN_ROWS_MENU);
}

static void open_news_result(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    if (page->count) {
        mmm_read_global_article(s, page->rows[0].id, JOB_OPEN_READ);
    } else if (page->next) {
        mmm_open_page(s, page->next);
    } else if (m->action == OPEN_NEW_OR_INDEX) {
        m->action = OPEN_INDEX;
        mmm_ui_board(s, m->open_board);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_NO_NEWS, NULL);
    }
}

/** Exhaust empty pages before falling back to the index or advancing to the next board. */
static void news_page(Session *s, const ArticlePage *news) {
    MmmUi *m = mmm_state(s);
    if (m->continuous || m->stream_paused) {
        mmm_map_article_page(m, news, NULL);
        m->stream_at = 0;
        m->stream_next = news->next;
        return;
    }
    if (mmm_scan_retry(&m->scan, news->count, news->next)) {
        mmm_new_page(s, news->next);
        return;
    }
    mmm_render_news(s, news);
}

static uint64_t scan_since(const MmmUi *m, const OperationResult *r) {
    return m->sequence_override ? m->session_since : r->since;
}

/* Reject a missing list before touching the previous window. Only a global
 * scan replaces the saved destinations and the manual continuation cursor. */
static void begin_scan_window(Session *s, MmmJob job, const OperationResult *r,
                              const OperationPage *page) {
    MmmUi *m = mmm_state(s);
    if (job == JOB_NEW_BEGIN && (!page || page->kind != OPERATION_PAGE_MMM_SCANLIST)) {
        return;
    }
    m->new_since = scan_since(m, r);
    m->new_until = r->until;
    if (job == JOB_OPEN_WINDOW && !m->stream_is_board) {
        mmm_open_page(s, 0);
        return;
    }
    if (job == JOB_NEW_BEGIN) {
        mmm_scan_begin(&m->scan, ktbbs_active(s) ? NULL : &page->data.mmm_scanlist);
        m->service_next = 0;
    } else {
        /* A single board filters by read status, independently of the scan date. */
        m->new_since = 0;
        m->scan.custom = 0;
    }
    m->screen = NEW_SCREEN;
    m->row_count = 0;
    m->stream_at = 0;
    m->stream_next = 0;
    m->stream_seen = 0;
    mmm_new_page(s, 0);
}

int mmm_scan_result(Session *s, MmmJob job, const OperationResult *r, const OperationPage *page) {
    MmmUi *m = mmm_state(s);
    switch (job) {
    case JOB_SEQUENCE: {
        const DisplayMenuView view = {
            .reading = {.sequence_at = scan_since(m, r), .session_sequence = m->sequence_override}};
        session_display_menu_or_notice(s, DISPLAY_SCAN_SEQUENCE_NOTICE, &view);
        break;
    }
    case JOB_NEW_BEGIN:
    case JOB_OPEN_WINDOW:
        begin_scan_window(s, job, r, page);
        break;
    case JOB_NEW_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            news_page(s, &page->data.articles);
        }
        break;
    case JOB_OPEN_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            open_news_result(s, &page->data.articles);
        }
        break;
    case JOB_SCANLIST:
        if (page && page->kind == OPERATION_PAGE_MMM_SCANLIST) {
            render_scanlist(s, &page->data.mmm_scanlist);
        }
        break;
    case JOB_SCANLIST_SAVE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCANLIST_SAVED, NULL);
        break;
    case JOB_LABEL:
        session_impl_queue_text(s, r->text);
        break;
    case JOB_STREAM_SEEN:
        m->stream_seen = 0;
        break;
    default:
        return 0;
    }
    return 1;
}
