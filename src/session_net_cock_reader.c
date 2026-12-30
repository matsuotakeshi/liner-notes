/* NET-COCK reads a header before accepting a selection. Article pages,
 * parent history and scan continuation share one reader per session. */
#include "session_net_cock.h"
#include "mmm_input.h"
#include <string.h>

static void flat_page(Session *s, uint32_t cursor, int descending, NetCockPage page) {
    NetCockUi *u = nc(s);
    OperationRequest *q;
    if (u->scanning) {
        const MmmNewsPage news = {
            .board = s->core.board,
            .cursor = cursor,
            .scope = ARTICLE_HERE,
            .since = u->since,
            .until = u->until,
            .descending = descending,
        };
        q = mmm_news_request(s, MMM_FILTERED_NEWS, news);
    } else {
        const MmmBrowseRange range = {.start = cursor, .descending = descending};
        q = mmm_browse_request(s, BROWSE_FLAT_LIST, range);
    }
    if (mmm_submit(s, q, JOB_NET_PAGE)) {
        u->page = page;
        u->direction = descending;
    }
}

static void header(Session *s, uint32_t id) {
    net_cock_operation(s, NET_HEADER, id, 0);
}

static void body(Session *s) {
    NetCockUi *u = nc(s);
    if (!u->selected) {
        mmm_bad_service_command(s);
        return;
    }
    mmm_read_board_article(s, u->selected, 0, JOB_NET_BODY);
}

static void scan_board(Session *s) {
    NetCockUi *u = nc(s);
    if (u->scan_index >= u->scan_count) {
        if (u->scan_count && u->until) {
            OperationRequest *q =
                mmm_sequence_request(s, BOARD_NET_COCK, NET_SCAN_COMMIT, u->until);
            mmm_submit(s, q, JOB_NET_OPERATION);
        }
        u->scanning = u->continuous = 0;
        session_display_menu_or_notice(s, DISPLAY_NET_SCAN_END, NULL);
        net_cock_home(s);
        return;
    }
    const DisplayListRow row = {.id = u->scan_boards[u->scan_index++]};
    const DisplayMenuView scan = {
        .row = &row, .list = {.scan_position = u->scan_index, .scan_total = u->scan_count}};
    session_display_menu_or_notice(s, DISPLAY_NET_SCAN_BOARD, &scan);
    u->write_board = 0;
    net_cock_choose_board_id(s, row.id);
}

void net_cock_scan_window(Session *s, const MmmScanList *list, uint64_t since, uint64_t until) {
    NetCockUi *u = nc(s);
    if (!mmm_scan_copy_ids(u->scan_boards, 0, list, &u->scan_count)) {
        mmm_bad_service_command(s);
        return;
    }
    u->since = since;
    u->until = until;
    u->scan_index = 0;
    scan_board(s);
}

void net_cock_board(Session *s) {
    NetCockUi *u = nc(s);
    u->selected = u->parent = u->last_read = u->list_cursor = 0;
    u->history_count = 0;
    u->common.screen = OPEN_SCREEN;
    if (u->write_board) {
        u->write_board = 0;
        mmm_ui_prepare_post(s, 0);
    } else {
        if (!u->scanning && u->common.board_has_children) {
            session_display_menu_or_notice(s, DISPLAY_NET_CHILD_BOARDS, NULL);
        }
        flat_page(s, 0, 0, u->scanning ? NC_HEADER_BODY : NC_HEADERS);
    }
}

void net_cock_reader_page(Session *s, const OperationPage *result, int search) {
    if (!result || result->kind != OPERATION_PAGE_ARTICLES) {
        return;
    }
    NetCockUi *u = nc(s);
    if (search) {
        u->page = NC_LIST_NAMES;
    }
    const ArticlePage *page = &result->data.articles;
    u->common.screen = OPEN_SCREEN;
    if (!page->count) {
        if (page->next) {
            flat_page(s, page->next, u->direction, u->page);
        } else if (u->scanning) {
            scan_board(s);
        } else {
            u->continuous = 0;
            session_display_menu_or_notice(s, DISPLAY_NET_READ_END, NULL);
        }
        return;
    }
    if (u->page == NC_HEADERS || u->page == NC_HEADER_BODY) {
        header(s, page->rows[0].id);
        return;
    }
    u->list_cursor = page->next;
    net_cock_article_list(s, page);
}

void net_cock_next_article(Session *s) {
    NetCockUi *u = nc(s);
    flat_page(s, u->selected ? u->selected + 1 : 0, 0, u->continuous ? NC_HEADER_BODY : NC_HEADERS);
}

static int navigate_list(Session *s, const char *word) {
    NetCockUi *u = nc(s);
    if (net_cock_equal(word, "MORE")) {
        if (!u->list_cursor) {
            mmm_bad_service_command(s);
        } else {
            flat_page(s, u->list_cursor, 0, u->page);
        }
        return 1;
    }
    if (net_cock_equal(word, "A") || net_cock_equal(word, "L")) {
        flat_page(s, 0, 0, net_cock_equal(word, "A") ? NC_LIST_NAMES : NC_LIST_IDS);
        return 1;
    }
    if (net_cock_equal(word, "N")) {
        net_cock_next_article(s);
        return 1;
    }
    if (net_cock_equal(word, "B")) {
        if (u->selected > 1) {
            flat_page(s, u->selected - 1, 1, NC_HEADERS);
        } else {
            mmm_bad_service_command(s);
        }
        return 1;
    }
    if (net_cock_equal(word, "T") || net_cock_equal(word, "E")) {
        flat_page(s, 0, net_cock_equal(word, "E"), NC_HEADERS);
        return 1;
    }
    return 0;
}

/* U and I request a header first. Keep the stack intact until the worker
 * returns a visible header, even when the request cannot be queued. */
static int navigate_history(Session *s, const char *word) {
    NetCockUi *u = nc(s);
    NetCockHistoryAction action;
    uint32_t target;
    if (net_cock_equal(word, "U")) {
        if (!u->parent || u->history_count >= NC_HISTORY_LIMIT) {
            mmm_bad_service_command(s);
            return 1;
        }
        action = NC_HISTORY_PARENT;
        target = u->parent;
    } else if (net_cock_equal(word, "I")) {
        if (!u->history_count) {
            mmm_bad_service_command(s);
            return 1;
        }
        action = NC_HISTORY_RETURN;
        target = u->history[u->history_count - 1];
    } else {
        return 0;
    }
    if (net_cock_operation(s, NET_HEADER, target, 0)) {
        u->back_action = action;
        if (action == NC_HISTORY_PARENT) {
            u->pending_history = u->selected;
        }
    }
    return 1;
}

static void commit_history(NetCockUi *u) {
    if (u->back_action == NC_HISTORY_PARENT && u->history_count < NC_HISTORY_LIMIT) {
        u->history[u->history_count++] = u->pending_history;
    } else if (u->back_action == NC_HISTORY_RETURN && u->history_count) {
        u->history_count--;
    }
    u->back_action = NC_HISTORY_NONE;
}

/* These reader keys dispatch on the word alone. V enables continuous
 * reading before the body request. Enter and R keep the previous setting. */
static int reader_key(Session *s, const char *word) {
    NetCockUi *u = nc(s);
    int continuous = net_cock_equal(word, "V");
    if (!*word || net_cock_equal(word, "R") || continuous) {
        if (continuous) {
            u->continuous = 1;
        }
        body(s);
        return 1;
    }
    if (navigate_list(s, word)) {
        return 1;
    }
    if (net_cock_equal(word, "W")) {
        mmm_ui_prepare_post(s, 0);
        return 1;
    }
    return navigate_history(s, word);
}

void net_cock_read_line(Session *s, NetInput c) {
    NetCockUi *u = nc(s);
    uint32_t id;
    if (net_cock_equal(c.word, "GROUP") && !*c.argument) {
        mmm_ui_subboards(s, s->core.board);
        if (u->common.screen == NOTES_SCREEN) {
            u->input = NC_BOARD_SELECT;
        }
        return;
    }
    if (reader_key(s, c.word)) {
        return;
    }
    if (net_cock_equal(c.word, "D") && u->selected) {
        u->input = NC_DELETE;
        return;
    }
    if (!strcmp(c.word, "!") && !*c.argument) {
        mmm_ui_open_management(s);
        return;
    }
    if (!strcmp(c.word, "$") && u->selected) {
        net_cock_subscription(s, s->core.board, c.argument);
        return;
    }
    if (mmm_number(c.word, &id) && !*c.argument) {
        u->page = NC_HEADERS;
        header(s, id);
        return;
    }
    mmm_bad_service_command(s);
}

void net_cock_reader_header(Session *s, const OperationContent *content) {
    NetCockUi *u = nc(s);
    if (!content || content->state != ARTICLE_VISIBLE) {
        return;
    }
    commit_history(u);
    u->selected = content->id;
    u->parent = content->parent;
    net_cock_article_header(s, content);
    if (u->page == NC_HEADER_BODY) {
        body(s);
    }
}

void net_cock_reader_body(Session *s, SessionResultView result) {
    NetCockUi *u = nc(s);
    const OperationContent *content = result.content;
    if (!content || content->state != ARTICLE_VISIBLE || !result.body) {
        u->continuous = u->scanning = 0;
        session_display_menu_or_notice(s, DISPLAY_NET_READ_UNAVAILABLE, NULL);
        return;
    }
    session_impl_queue_text(s, result.body);
    session_impl_queue_text(s, "\r\n");
    u->last_read = content->id;
    if (!session_core_live(&s->core)) {
        return;
    }
    const MmmReadReceipt receipt = {.board = s->core.board, .article = content->id};
    if (!mmm_submit(s, mmm_seen_request(s, receipt), JOB_NET_SEEN)) {
        u->continuous = u->scanning = 0;
    }
}
