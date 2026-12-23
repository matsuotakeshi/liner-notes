/* VS request completion and reading progress. Page data and bodies are borrowed
 * only while handling a result. Input routing stays in session_vs.c. */
#include "session_vs.h"
#include <string.h>

int vs_request_setting(Session *s, VsCoreAction action, uint32_t id, int scope, uint32_t cursor,
                       uint64_t stamp) {
    OperationRequest *q = mmm_scoped_request(s, BOARD_VS, action, id, scope);
    if (!q) {
        return 0;
    }
    q->cursor = cursor;
    q->until = stamp;
    return mmm_submit(s, q, JOB_VS_SETTING);
}

static void stop_scan(VsUi *u) {
    u->scan = u->automatic = u->await_start = u->next_display = 0;
}

void vs_home(Session *s) {
    VsUi *u = vs(s);
    stop_scan(u);
    u->common.screen = MAIN_SCREEN;
    u->input = VS_IDLE;
    u->posting = 0;
    u->direct = (VsDirect){0};
}

static int lookup_board(Session *s, const char *name) {
    OperationRequest *q = mmm_board_lookup_request(s, name, MMM_NET_DIRECTORY, 0);
    return mmm_submit(s, q, JOB_VS_LOOKUP);
}

int vs_select_board_id(Session *s, uint32_t id) {
    if (!id) {
        return lookup_board(s, "#0");
    }
    mmm_ui_board_menu(s, id);
    return s->core.pending != 0;
}

int vs_select_board(Session *s, const char *target) {
    uint32_t id;
    if (mmm_board_number(target, &id)) {
        return vs_select_board_id(s, id);
    }
    return lookup_board(s, target);
}

void vs_read_body(Session *s, uint32_t id) {
    mmm_read_board_article(s, id, 0, JOB_VS_BODY);
}

void vs_request_page(Session *s, VsPageMode mode, uint32_t root, uint32_t cursor, int backwards,
                     int filter) {
    VsUi *u = vs(s);
    OperationRequest *q = mmm_scoped_request(s, BOARD_VS, VS_PAGE, root, mode == VS_GROUP);
    if (!q) {
        return;
    }
    q->cursor = cursor;
    q->descending = backwards;
    if (filter) {
        q->since = u->since;
        q->until = u->scan && u->until ? u->until - 1 : u->until;
    }
    if (mmm_submit(s, q, JOB_VS_PAGE)) {
        u->page = mode;
        u->page_backwards = backwards;
    }
}

void vs_next_board(Session *s) {
    VsUi *u = vs(s);
    if (u->board_at < u->board_count) {
        vs_select_board_id(s, u->boards[u->board_at++]);
    } else if (u->targets_next) {
        vs_request_setting(s, VS_TARGETS, u->scope, 0, u->targets_next, 0);
    } else {
        vs_home(s);
        if (!session_display_emit(s, DISPLAY_NEWS_COMPLETE)) {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_VS_NEWS_COMPLETE, NULL);
        }
    }
}

void vs_next_article(Session *s) {
    VsUi *u = vs(s);
    if (u->related) {
        if (u->group_root) {
            vs_request_page(s, VS_SELECT, u->group_root, u->continuation, 0, 1);
        } else {
            vs_request_page(s, VS_GROUP, 0, u->root_cursor, 0, 0);
        }
    } else {
        vs_request_page(s, VS_SELECT, 0, u->continuation, 0, 1);
    }
}

void vs_board(Session *s) {
    VsUi *u = vs(s);
    u->current = u->root = u->selector_root = u->group_root = u->root_cursor = u->continuation = 0;
    u->read_related = u->descending = 0;
    u->input = VS_IDLE;
    u->news_current = u->news_previous = 0;
    if (u->posting) {
        u->common.screen = BOARD_SCREEN;
        mmm_ui_prepare_post(s, u->direct.parent);
        if (!s->core.pending) {
            u->posting = 0;
            u->direct = (VsDirect){0};
        }
    } else if (u->scan) {
        u->common.screen = NEW_SCREEN;
        vs_request_setting(s, VS_WINDOW, s->core.board, 0, 0, 0);
    } else {
        u->common.screen = BOARD_SCREEN;
        session_menu_wrap(s, u->common.board_title);
        vs_menu(s, 0);
    }
}

static void exhausted(Session *s) {
    VsUi *u = vs(s);
    if (!u->scan) {
        if (!session_display_emit(s, DISPLAY_READER_END)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_NO_MORE, NULL);
        }
        return;
    }
    if (u->related && u->group_root) {
        u->root_cursor = u->group_root + 1;
        u->group_root = u->continuation = 0;
        vs_next_article(s);
        return;
    }
    if (!vs_request_setting(s, VS_COMMIT, s->core.board, 0, 0, u->until)) {
        vs_home(s);
    }
}

/* A sparse page can advance the root search or the current thread. Never
 * commit a scan window until both continuations have been exhausted. */
static void page_result(Session *s, const ArticlePage *p) {
    VsUi *u = vs(s);
    if (u->page == VS_LIST) {
        u->common.next = u->filtered_list ? 0 : p->next;
        DisplayListView view = {.next = u->common.next, .continuation = p->next != 0};
        session_display_article_page(s, p, view);
        return;
    }
    if (!p->count) {
        if (p->next) {
            if (u->page == VS_GROUP) {
                u->root_cursor = p->next;
            } else if (u->scan) {
                u->continuation = p->next;
            }
            vs_request_page(s, u->page, u->scan ? u->group_root : u->selector_root, p->next,
                            u->page_backwards, u->scan && u->page != VS_GROUP);
        } else {
            exhausted(s);
        }
        return;
    }
    if (u->page == VS_GROUP) {
        u->group_root = p->rows[0].id;
        u->continuation = 0;
        vs_next_article(s);
    } else {
        uint32_t id = p->rows[0].id;
        if (u->scan) {
            u->continuation = id + 1;
            u->news_previous = u->news_current;
            u->news_current = id;
        }
        vs_read_body(s, id);
    }
}

static void settings_result(Session *s, const OperationResult *r, const OperationPage *p) {
    VsUi *u = vs(s);
    if (r->service_action == VS_MODE_GET || r->service_action == VS_MODE_SET) {
        u->restore_mode = 0;
        u->related = r->service_number != 0;
        if (r->service_action == VS_MODE_SET) {
            session_display_menu_or_notice(s, DISPLAY_VS_ORDER_SAVED,
                                           &(DisplayMenuView){.reading = {.related = u->related}});
        } else {
            vs_menu(s, 0);
        }
    } else if (r->service_action == VS_TARGETS && p && p->kind == OPERATION_PAGE_MMM_SCANLIST) {
        const MmmScanList *list = &p->data.mmm_scanlist;
        u->targets_next = r->service_next;
        if (u->manual_list) {
            session_display_scan_rows(s, DISPLAY_VS_SCAN_TARGET_ROW, list, SCAN_ROWS_MENU);
            if (u->targets_next) {
                vs_request_setting(s, VS_TARGETS, u->scope, 1, u->targets_next, 0);
            } else {
                u->manual_list = 0;
            }
        } else {
            u->board_count = list->count;
            u->board_at = 0;
            for (unsigned i = 0; i < list->count; i++) {
                u->boards[i] = list->rows[i].board;
            }
            vs_next_board(s);
        }
    } else if (r->service_action == VS_WINDOW) {
        u->since = r->since;
        u->until = r->until;
        if (u->scan) {
            const DisplayMenuView view = {
                .reading = {.title = u->common.board_title, .automatic = u->automatic}};
            session_display_wrapped_menu(s, DISPLAY_VS_SCAN_START, &view);
            vs_news_order(s);
            if (u->automatic) {
                vs_next_article(s);
            } else {
                u->await_start = 1;
                vs_menu(s, 0);
            }
        } else {
            session_display_menu_or_notice(
                s, DISPLAY_VS_POINTER_VALUE,
                &(DisplayMenuView){.reading = {.sequence_at = r->since}});
        }
    } else if (r->service_action == VS_COMMIT && u->scan) {
        vs_next_board(s);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_SETTING_SAVED, NULL);
    }
}

static void failed_result(VsUi *u, MmmJob job) {
    if (job == JOB_BOARD || job == JOB_VS_LOOKUP || job == JOB_PREPARE) {
        u->direct = (VsDirect){0};
        u->posting = 0;
    }
    if (job == JOB_BOARD || job == JOB_VS_BODY || job == JOB_VS_PAGE || job == JOB_VS_SETTING ||
        job == JOB_VS_MARK) {
        stop_scan(u);
        u->restore_mode = 0;
    }
}

/* Display the visible body before requesting the read mark on a live session. */
static void article_result(Session *s, const OperationContent *content, const char *body) {
    VsUi *u = vs(s);
    if (!content || content->state != ARTICLE_VISIBLE || !body) {
        stop_scan(u);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MESSAGE_UNAVAILABLE, NULL);
        return;
    }
    const DisplayListRow row = {
        .id = content->id, .author = content->author, .title = content->title};
    if (!u->scan && u->read_related) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_VS_RELATED, NULL);
    }
    session_display_wrapped_menu(s, DISPLAY_ARTICLE_BODY_HEADER, &(DisplayMenuView){.row = &row});
    session_impl_queue_text(s, body);
    session_impl_queue_text(s, "\r\n");
    u->current = content->id;
    u->root = content->root;
    strcpy(u->author, content->author);
    u->common.screen = u->scan ? NEW_SCREEN : OPEN_SCREEN;
    if (!session_core_live(&s->core)) {
        return;
    }
    const MmmReadReceipt receipt = {.board = s->core.board, .article = content->id};
    if (!mmm_submit(s, mmm_seen_request(s, receipt), JOB_VS_MARK)) {
        stop_scan(u);
    }
}

void vs_result(Session *s, MmmJob job, const OperationResult *r, SessionResultView result) {
    VsUi *u = vs(s);
    const OperationPage *p = result.page;
    const OperationContent *c = result.content;
    if (result.status != SESSION_RESULT_OK) {
        failed_result(u, job);
        return;
    }
    switch (job) {
    case JOB_VS_LOOKUP:
        if (r->service_number) {
            vs_select_board_id(s, r->service_number);
        }
        break;
    case JOB_VS_SETTING:
        settings_result(s, r, p);
        break;
    case JOB_VS_PAGE:
        if (p && p->kind == OPERATION_PAGE_ARTICLES) {
            page_result(s, &p->data.articles);
        }
        break;
    case JOB_VS_BODY:
        article_result(s, c, result.body);
        break;
    case JOB_VS_MARK:
        if (u->automatic) {
            u->next_display = 1;
        }
        break;
    case JOB_MAIL:
        if (c && c->kind == 2) {
            u->current = c->id;
            u->mail_reading = 1;
        } else if (r->mail_action == 'D' || (p && p->kind == OPERATION_PAGE_MAIL)) {
            u->mail_reading = 0;
        }
        if (r->mail_action == 'D') {
            u->current = 0;
        }
        break;
    case JOB_PREPARE:
        if (*u->direct.title) {
            mmm_ui_editor(s, u->direct.title);
        }
        u->direct = (VsDirect){0};
        break;
    case JOB_POST:
        u->posting = 0;
        break;
    case JOB_VS_TOPIC: {
        static const MmmTopicDisplay display = {
            .posted = DISPLAY_TOPIC_POST_NOTICE,
            .deleted = DISPLAY_TOPIC_DELETE_NOTICE,
            .row = DISPLAY_TOPIC_ENTRY,
            .empty = DISPLAY_SCREEN_COUNT,
            .policy = TOPIC_REQUIRE_ROWS,
        };
        const ConferenceReply *receipt = mmm_topic_display(s, &u->topic, p, &display);
        if (receipt) {
            mmm_topic_request(s, JOB_VS_TOPIC, TOPIC_SEEN, receipt->position, NULL);
        }
        break;
    }
    default:
        break;
    }
}

void vs_tick(Session *s) {
    if (s->core.pending) {
        return;
    }
    VsUi *u = vs(s);
    if (u->restore_mode) {
        u->restore_mode = 0;
        if (!vs_request_setting(s, VS_MODE_GET, 0, 0, 0, 0)) {
            mmm_prompt(s);
        }
    } else if (u->automatic && u->next_display && session_output_drained(s)) {
        u->next_display = 0;
        vs_next_article(s);
    } else {
        vs_flush_telegrams(s);
    }
}

int vs_automatic(const Session *s) {
    return vs_view(s)->automatic;
}

int vs_scan_cancelled(Session *s) {
    VsUi *u = vs(s);
    int cancelled = u->scan_cancelled;
    u->scan_cancelled = 0;
    return cancelled;
}

void vs_scan_stop(Session *s) {
    VsUi *u = vs(s);
    if (!u->scan) {
        return;
    }
    vs_home(s);
    u->scan_cancelled = s->core.pending != 0;
    mmm_prompt(s);
}
