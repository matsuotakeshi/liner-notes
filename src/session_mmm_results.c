/* MMM family completion handlers borrow the operation and projection for this call only.
 * Only the session owns navigation state and may submit the next request. */
#include "session_mmm_internal.h"
#include "session_big_model.h"
#include "session_wani_bbs.h"
#include "session_net_cock.h"
#include "session_vs.h"
#include "session_wwiv.h"
#include "session_erika_k.h"
#include "terminal_pager.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/** Retain only the visible page's ID mapping. The profile menu uses the new
 * cursor and group hints even if rendering the list failed. */
static void render_boards(Session *s, const ArticleBoardsPage *page) {
    MmmUi *m = mmm_state(s);
    m->row_count = page->count;
    m->next = page->next;
    const int track_groups = net_cock_active(s);
    if (track_groups) {
        m->listed_groups = 0;
    }
    for (unsigned i = 0; i < page->count; i++) {
        m->rows[i] = page->rows[i].id;
        if (track_groups) {
            m->listed_groups |= page->rows[i].has_children;
        }
    }
    const int map = erika_active(s) ? erika_view(s)->map : 0;
    if (!session_display_emit_boards(s, page, m->parent, map)) {
        session_display_unavailable(s);
    }
    mmm_menu(s, 1);
}

static void render_index(Session *s, const ArticleNotesPage *page) {
    MmmUi *m = mmm_state(s);
    m->screen = INDEX_SCREEN;
    m->row_count = page->count;
    m->next = page->next;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleNoteRow *row = &page->rows[i];
        m->rows[i] = row->summary.id;
        rows[i] = (DisplayListRow){.article = &row->summary,
                                   .number = i + 1,
                                   .author = row->author,
                                   .replies = row->replies};
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, (DisplayListView){.next = page->next},
                                   rows, page->count)) {
        session_display_unavailable(s);
    }
}

static void browse_result(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    /* Filtered pages can be empty in every list mode. Follow their cursor first. */
    if (!page->count && page->next) {
        mmm_continue_browse(s, page->next);
        return;
    }
    if (big_model_active(s)) {
        big_model_articles(s, page, m->browse == BROWSE_FLAT_BODY);
        return;
    }
    if (m->browse == BROWSE_FLAT_BODY) {
        if (page->count) {
            mmm_ui_read_article(s, page->rows[0].id);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_NO_VISIBLE_ARTICLES, NULL);
        }
        return;
    }
    if (m->browse >= BROWSE_FLAT_LIST) {
        ktbbs_render_articles(s, page, m->browse == BROWSE_KTBBS_TITLE);
        return;
    }
    if (m->browse == BROWSE_RESPONSE) {
        uint32_t before = m->number_seen;
        m->number_seen += page->count;
        if (m->target > before && m->target <= m->number_seen) {
            mmm_ui_read_article(s, page->rows[m->target - before - 1].id);
            return;
        }
        if (page->next) {
            mmm_continue_browse(s, page->next);
            return;
        }
    } else if (page->count) {
        uint32_t id = page->rows[0].id;
        if (m->browse == BROWSE_INDEX) {
            unsigned end = page->count < 5 ? page->count : 5;
            mmm_index_page(s, page->rows[end - 1].id);
            return;
        }
        if (m->browse == BROWSE_TITLES) {
            DisplayListRow rows[DISPLAY_LIST_MAX];
            for (unsigned i = 0; i < page->count; i++) {
                rows[i] = (DisplayListRow){.article = &page->rows[i]};
            }
            if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS,
                                           (DisplayListView){.titles_only = 1}, rows,
                                           page->count)) {
                session_display_unavailable(s);
            }
            return;
        }
        if (m->browse != BROWSE_EXACT || id == m->target) {
            if (m->search_next) {
                m->search_next = id > 1 ? id - 1 : 0;
            }
            mmm_ui_read_article(s, id);
            return;
        }
    }
    if (m->search_next) {
        m->search_next = 0;
    } else if (m->browse == BROWSE_READ && m->browse_root) {
        if (m->descending) {
            mmm_ui_read_article(s, m->root);
            return;
        }
        mmm_ui_browse(s, BROWSE_READ, 0, m->root + 1, 0, m->unread != 0);
        return;
    }
    session_display_menu_or_notice(s, DISPLAY_GUIDE_NOTE_NOT_FOUND, NULL);
}

static MmmArticlePage *article_page(Session *s) {
    if (ktbbs_active(s)) {
        return &((KtbbsUi *)s->ui_binding.state)->page;
    }
    if (big_model_active(s)) {
        return &((BigModelUi *)s->ui_binding.state)->page;
    }
    return NULL;
}

static void discard_article_page(MmmArticlePage *page) {
    if (page->body) {
        OPENSSL_cleanse(page->body, strlen(page->body));
        free(page->body);
    }
    *page = (MmmArticlePage){0};
}

void mmm_clear_article_page(Session *s) {
    MmmArticlePage *page = article_page(s);
    if (page) {
        discard_article_page(page);
    }
}

static void request_seen(Session *s, uint32_t board, uint32_t article) {
    OperationRequest *q = mmm_request(s, 's');
    if (q) {
        q->board = board;
        q->number = article;
        mmm_submit(s, q, JOB_SEEN);
    }
}

void mmm_next_article_page(Session *s) {
    MmmArticlePage *page = article_page(s);
    if (!page || !page->body) {
        return;
    }
    char output[8192];
    int more = terminal_pager_render(page->body, &page->offset, s->connection.columns,
                                     s->connection.rows, output, sizeof(output));
    if (more >= 0) {
        session_impl_queue_text(s, output);
    }
    if (more > 0) {
        return;
    }
    uint32_t board = page->board;
    uint32_t article = page->article;
    discard_article_page(page);
    if (more == 0) {
        request_seen(s, board, article);
    }
}

/* Return false only for immediate output. A failed allocation must not
 * fall through to the unpaged path and submit a seen request. */
static int start_article_page(Session *s, const OperationContent *c, const char *body) {
    const MmmUi *m = mmm_view(s);
    if (!m->pager || (ktbbs_active(s) && m->screen != OPEN_SCREEN)) {
        return 0;
    }
    MmmArticlePage *page = article_page(s);
    if (!page) {
        return 0;
    }
    discard_article_page(page);
    size_t bytes = strlen(body) + 1;
    page->body = malloc(bytes);
    if (!page->body) {
        DisplayScreen error =
            ktbbs_active(s) ? DISPLAY_GUIDE_KT_PAGE_ERROR : DISPLAY_GUIDE_BIG_PAGE_UNAVAILABLE;
        session_display_menu_or_notice(s, error, NULL);
        return 1;
    }
    memcpy(page->body, body, bytes);
    page->article = c->id;
    page->board = c->board;
    mmm_next_article_page(s);
    return 1;
}

static void render_article(Session *s, const OperationContent *c, const char *body) {
    if (wani_active(s)) {
        wani_render_article(s, c);
    } else if (big_model_active(s)) {
        big_model_header(s, c->id, c->at, c->author, c->title);
    } else {
        const DisplayListRow row = {
            .id = c->id, .parent = c->parent, .author = c->author, .title = c->title};
        const DisplayMenuView view = {.row = &row, .reading = {.root_id = c->root}};
        session_display_menu_or_notice(s, DISPLAY_NOTE_CONTENT_HEADING, &view);
        if (mmm_is_mash(s) && c->parent) {
            session_display_menu_or_notice(s, DISPLAY_NOTE_PARENT_HINT, &view);
        }
    }
    if (!start_article_page(s, c, body)) {
        session_impl_queue_text(s, body);
        request_seen(s, c->board, c->id);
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
    for (unsigned i = 0; i < list->count; i++) {
        const MmmScanBoard *row = &list->rows[i];
        const DisplayListRow entry = {.number = i + 1, .id = row->board, .title = row->title};
        const DisplayMenuView view = {.row = &entry,
                                      .reading = {.scan_label = row->label,
                                                  .scan_index = row->mode == MMM_SCAN_INDEX,
                                                  .scan_fallback = row->mode == MMM_SCAN_FALLBACK}};
        session_display_menu_or_notice(s, DISPLAY_PERSONAL_SCAN_ROW, &view);
    }
}

static void begin_new(Session *s, const OperationResult *r, const MmmScanList *list) {
    MmmUi *m = mmm_state(s);
    m->new_since = m->sequence_override ? m->session_since : r->since;
    m->new_until = r->until;
    m->stream_at = m->stream_next = m->stream_seen = 0;
    mmm_scan_begin(&m->scan, ktbbs_active(s) ? NULL : list);
    m->screen = NEW_SCREEN;
    m->row_count = 0;
    m->service_next = 0;
    mmm_new_page(s, 0);
}

static void open_news_result(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    if (page->count) {
        mmm_simple_operation(s, 'Z', EXTRA_DIRECT, page->rows[0].id, JOB_OPEN_READ);
    } else if (page->next) {
        mmm_open_page(s, page->next);
    } else if (m->action == OPEN_NEW_OR_INDEX) {
        m->action = OPEN_INDEX;
        mmm_ui_board(s, m->open_board);
    } else {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_SCAN_NO_NEWS, NULL);
    }
}

static void apply_preferences(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    if (!r->preferences) {
        return;
    }
    if (big_model_active(s)) {
        big_model_set_menu_mode(s, r->menu_mode);
    }
    m->language = (Language)r->language;
    m->pager = r->pager;
    m->editor = r->editor_preference;
    m->ui_aux = r->ui_aux;
    if (r->columns && r->rows) {
        session_dimensions(s, r->columns, r->rows);
    }
}

/** Restore settings before entering the active dialect. Some entry points prompt themselves. */
static void signed_in(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    apply_preferences(s, r);
    session_display_restore_language(s, r->display_language, &m->language);
    /* Login supplies a menu mode even when no preferences were returned. */
    if (!r->preferences && big_model_active(s)) {
        big_model_set_menu_mode(s, r->menu_mode);
    }
    time_t started = time(NULL);
    m->login_at = started > 0 ? (uint64_t)started : 0;
    if (r->registration.status == REG_ACTIVE) {
        session_display_registration(s, &r->registration);
    }
    if (!net_cock_active(s)) {
        session_display_menu_or_notice(s, DISPLAY_MMM_SIGNED_IN, NULL);
    }
    m->screen = MAIN_SCREEN;
    if (net_cock_active(s)) {
        net_cock_login(s, r);
    } else if (vs_active(s)) {
        vs_enter(s);
    } else if (wwiv_active(s)) {
        wwiv_enter(s);
    } else if (erika_active(s)) {
        erika_enter(s, r);
    } else {
        mmm_menu(s, 1);
        mmm_prompt(s);
    }
}

static DisplayScreen failure_notice(const Session *s, MmmJob job) {
    switch (job) {
    case JOB_AUTH:
    case JOB_UNLOCK:
        return DISPLAY_DIALOG_AUTH_DENIED;
    case JOB_OFF:
        return DISPLAY_GUIDE_SEQUENCER_SAVE_FAILED;
    case JOB_TRANSFER:
        return net_cock_active(s) ? DISPLAY_TRANSFER_UNAVAILABLE
                                  : DISPLAY_DIALOG_OPERATION_UNAVAILABLE;
    case JOB_WANI_PASSWORD:
        return DISPLAY_AUTH_PASSWORD_CHANGE_FAILED;
    case JOB_WANI_SIGNATURE:
        return DISPLAY_WANI_SIGNATURE_INSERT_FAILED;
    case JOB_MANAGE:
        return wani_active(s) ? DISPLAY_WANI_MANAGE_FAILED : DISPLAY_DIALOG_OPERATION_UNAVAILABLE;
    default:
        return DISPLAY_DIALOG_OPERATION_UNAVAILABLE;
    }
}

static DisplayScreen door_failure_notice(DoorRequestError error) {
    switch (error) {
    case DOOR_REQUEST_UNKNOWN:
        return DISPLAY_GUIDE_DOOR_UNKNOWN;
    case DOOR_REQUEST_DENIED:
        return DISPLAY_GUIDE_DOOR_DENIED;
    case DOOR_REQUEST_FULL:
        return DISPLAY_GUIDE_DOOR_FULL;
    default:
        return DISPLAY_GUIDE_DOOR_FAILED;
    }
}

/** A listing takes precedence. An active Door owns the terminal until it returns. */
static void door_result(Session *s, const OperationResult *r, const OperationPage *page) {
    if (page && page->kind == OPERATION_PAGE_DOORS) {
        if (!session_display_emit_doors(s, &page->data.doors, 0)) {
            session_display_unavailable(s);
        }
        mmm_menu(s, 1);
    } else if (s->connection.door) {
        session_impl_queue_text(s, r->text);
    } else {
        session_display_menu_or_notice(s, door_failure_notice(r->feedback.door_error), NULL);
    }
}

/** A failed ERIKA scan may already have submitted another request. Do not prompt in between. */
static void failed_operation(Session *s, MmmJob job, const OperationResult *r,
                             SessionResultView projection) {
    MmmUi *m = mmm_state(s);
    if (job == JOB_TRANSFER) {
        s->connection.zmodem_start = 0;
    }
    if (vs_active(s)) {
        vs_result(s, job, r, projection);
    }
    if (net_cock_active(s)) {
        net_cock_result(s, job, r, projection);
    }
    if (wwiv_active(s)) {
        wwiv_result(s, job, r, projection);
    }
    if (erika_active(s)) {
        erika_result(s, job, r, projection);
        if (job == JOB_ERIKA_SCAN_INDEX && s->core.pending) {
            return;
        }
    }
    if (job == JOB_STREAM_READ) {
        mmm_prompt(s);
        return;
    }
    if (job == JOB_STREAM_SEEN) {
        m->stream_seen = 0;
        mmm_stream_pause(s);
    }
    if (job == JOB_NAMED || job == JOB_BOARD || job == JOB_UNLOCK || job == JOB_NEW_BEGIN ||
        job == JOB_NEW_PAGE || job == JOB_OPEN_WINDOW) {
        m->continuous = m->stream_paused = m->stream_is_board = m->topics = 0;
    }
    if (job == JOB_GAME) {
        door_result(s, r, NULL);
    } else {
        session_display_menu_or_notice(s, failure_notice(s, job), NULL);
    }
    mmm_prompt(s);
}

static void board_action(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    if (m->action == OPEN_POST) {
        mmm_ui_prepare_post(s, 0);
    } else if (m->action == OPEN_INDEX) {
        mmm_index_page(s, 0);
    } else if (m->action == OPEN_BASE) {
        mmm_ui_browse(s, BROWSE_EXACT, 0, m->target, 0, 0);
    } else {
        const DisplayListRow row = {.id = r->board, .title = m->board_title};
        const DisplayMenuView heading = {.row = &row};
        if (big_model_active(s)) {
            session_display_wrapped_menu(s, DISPLAY_BOARD_ENTER_HEADING, &heading);
        } else {
            session_display_menu_or_notice(s, DISPLAY_BOARD_ENTER_HEADING, &heading);
        }
        mmm_menu(s, 1);
    }
}

/** A password challenge, subboard or scan must not reset the current article selection. */
static void board_entered(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    m->board_has_children = r->board_has_children;
    if (r->service_action == '1') {
        m->lock = r->board_grant;
        m->input = INPUT_BOARD_PASSWORD;
    } else if (r->service_action == '7' && !wwiv_active(s)) {
        mmm_ui_subboards(s, r->board);
    } else if (mmm_open_new_only(m)) {
        m->open_board = r->board;
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'C', 0, JOB_OPEN_WINDOW);
    } else {
        snprintf(m->board_title, sizeof(m->board_title), "%.80s", r->service_text);
        m->screen = BOARD_SCREEN;
        m->article = m->root = m->note_parent = m->search_next = 0;
        m->search_responses = 0;
        m->search[0] = 0;
        if (ktbbs_active(s) && ktbbs_board_ready(s)) {
            return;
        }
        if (wani_active(s) && wani_board_enter(s)) {
            return;
        }
        if (net_cock_active(s)) {
            net_cock_board(s);
            return;
        }
        if (vs_active(s)) {
            vs_board(s);
            return;
        }
        if (wwiv_active(s)) {
            wwiv_board(s);
            return;
        }
        if (erika_active(s)) {
            erika_board_ready(s);
            return;
        }
        board_action(s, r);
    }
}

static int handle_board_result(Session *s, MmmJob job, const OperationResult *r,
                               SessionResultView projection) {
    const OperationPage *page = projection.page;
    MmmUi *m = mmm_state(s);
    switch (job) {
    case JOB_BOARDS:
        if (page && page->kind == OPERATION_PAGE_BOARDS) {
            if (wwiv_active(s)) {
                wwiv_result(s, job, r, projection);
            } else {
                render_boards(s, &page->data.boards);
            }
        }
        break;
    case JOB_NAMED:
        if (r->service_number) {
            mmm_ui_board(s, r->service_number);
        }
        break;
    case JOB_UNLOCK:
        mmm_ui_board(s, m->board_target);
        break;
    case JOB_BOARD:
        board_entered(s, r);
        break;
    case JOB_INDEX:
        if (page && page->kind == OPERATION_PAGE_NOTES) {
            render_index(s, &page->data.notes);
        }
        break;
    case JOB_BROWSE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            browse_result(s, &page->data.articles);
        }
        break;
    default:
        return 0;
    }
    return 1;
}

/** Forward only explicit private jobs. JOB_NONE and JOB_SEEN require no display. */
static void dialect_result(Session *s, MmmJob job, const OperationResult *r,
                           SessionResultView projection) {
    switch (job) {
    case JOB_WWIV_SETTING:
    case JOB_WWIV_SCAN_BOARDS:
    case JOB_WWIV_TITLES:
    case JOB_WWIV_NEXT:
    case JOB_WWIV_BODY:
    case JOB_WWIV_SEEN:
    case JOB_WWIV_SYSOP_MAIL:
    case JOB_WWIV_ACTIVITY:
        wwiv_result(s, job, r, projection);
        break;
    case JOB_ERIKA_SETTINGS:
    case JOB_ERIKA_INDEX:
    case JOB_ERIKA_SCAN_BOARDS:
    case JOB_ERIKA_SCAN_INDEX:
    case JOB_ERIKA_APPEND_PAGE:
    case JOB_ERIKA_BODY:
    case JOB_ERIKA_SEEN:
    case JOB_ERIKA_ACTIVITY:
    case JOB_ERIKA_SYSOP_MAIL:
        erika_result(s, job, r, projection);
        break;
    case JOB_VS_PAGE:
    case JOB_VS_BODY:
    case JOB_VS_MARK:
    case JOB_VS_SETTING:
    case JOB_VS_LOOKUP:
    case JOB_VS_TOPIC:
        vs_result(s, job, r, projection);
        break;
    case JOB_NET_PAGE:
    case JOB_NET_HEADER:
    case JOB_NET_BODY:
    case JOB_NET_SEEN:
    case JOB_NET_OPERATION:
    case JOB_NET_PEERS:
    case JOB_NET_TOPIC:
    case JOB_NET_DRAFT:
    case JOB_NET_FIND:
    case JOB_NET_DRAFT_SAVE:
        net_cock_result(s, job, r, projection);
        break;
    case JOB_WANI_MODE:
    case JOB_WANI_CONFIG:
    case JOB_WANI_RESOLVE:
    case JOB_WANI_PAGE:
    case JOB_WANI_WINDOW:
    case JOB_WANI_SCAN:
    case JOB_WANI_PERSONAL:
    case JOB_WANI_PASSWORD:
    case JOB_WANI_TOPIC:
    case JOB_WANI_SIGNATURE:
        wani_result(s, job, r, projection);
        break;
    default:
        break;
    }
}

/** Stream reads retain their article and board for the next step. Open resets search. */
static void article_result(Session *s, MmmJob job, SessionResultView projection) {
    MmmUi *m = mmm_state(s);
    const OperationContent *c = projection.content;
    if (!c || c->state != ARTICLE_VISIBLE) {
        if (job != JOB_STREAM_READ) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_NOTE_UNAVAILABLE, NULL);
        }
        return;
    }
    if (job == JOB_STREAM_READ) {
        render_article(s, c, projection.body);
        if (!m->stream_is_board) {
            m->sequence_read = 1;
        }
        m->stream_seen = c->id;
        m->stream_seen_board = c->board;
        return;
    }
    if (job == JOB_NEW_READ) {
        m->sequence_read = 1;
    } else {
        m->root = c->root;
        m->article = c->id;
        m->note_parent = c->parent;
        m->screen = OPEN_SCREEN;
        if (job == JOB_OPEN_READ) {
            m->sequence_read = 1;
            m->search_next = 0;
            m->search_responses = 0;
            m->search[0] = 0;
            m->page_start = 0;
        }
    }
    render_article(s, c, projection.body);
}

static int handle_composition_result(Session *s, MmmJob job, const OperationResult *r,
                                     SessionResultView projection) {
    MmmUi *m = mmm_state(s);
    switch (job) {
    case JOB_PREPARE: {
        uint32_t parent = m->post_parent;
        uint32_t board = wwiv_active(s) ? m->note_board : s->core.board;
        mmm_clear_composition(m);
        m->post_parent = parent;
        m->note_board = board;
        m->input = INPUT_TITLE;
        if (vs_active(s)) {
            vs_result(s, job, r, projection);
        }
        break;
    }
    case JOB_NOTE_DRAFT_STATUS:
        if (r->draft_revision) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_RESUME, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_EMPTY, NULL);
        }
        break;
    case JOB_NOTE_DRAFT_DROP:
        if (r->draft_revision) {
            OperationRequest *q = mmm_request(s, 'X');
            if (q) {
                q->cursor = r->draft_revision;
                mmm_submit(s, q, JOB_NOTE_DRAFT_DROPPED);
            }
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_MISSING, NULL);
        }
        break;
    case JOB_NOTE_DRAFT_DROPPED:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_REMOVED, NULL);
        break;
    case JOB_NOTE_DRAFT:
        if (!mmm_restore_note_draft(m, r)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_EMPTY, NULL);
        }
        break;
    case JOB_NOTE_DRAFT_SAVE:
        m->note_draft_revision = r->draft_revision;
        session_display_menu_or_notice(s, DISPLAY_GUIDE_DRAFT_SAVED, NULL);
        break;
    case JOB_NOTE_CHANGE:
        session_display_menu_or_notice(s, DISPLAY_GUIDE_ARTICLE_UPDATED, NULL);
        break;
    case JOB_POST: {
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        const DisplayListRow saved = {.id = s->core.current};
        session_display_menu_or_notice(s, DISPLAY_MMM_POST_SAVED,
                                       &(DisplayMenuView){.row = &saved});
        if (vs_active(s)) {
            vs_result(s, job, r, projection);
        }
        if (m->screen == INDEX_SCREEN && !ktbbs_active(s) && !big_model_active(s) &&
            !wani_active(s) && !erika_active(s)) {
            mmm_index_page(s, m->page_start);
        }
        break;
    }
    default:
        return 0;
    }
    return 1;
}

static int handle_personal_result(Session *s, MmmJob job, const OperationResult *r,
                                  SessionResultView projection) {
    MmmUi *m = mmm_state(s);
    switch (job) {
    case JOB_SIGNATURE_EDIT:
        mmm_clear_composition(m);
        strcpy(m->body, r->draft_body);
        m->signature_editing = 1;
        m->input = INPUT_EDITOR;
        break;
    case JOB_SIGNATURE_SAVE:
        mmm_clear_composition(m);
        m->input = INPUT_NONE;
        if (wani_active(s)) {
            session_display_menu_or_notice(s, DISPLAY_WANI_SIGNATURE_SAVED, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_SAVED, NULL);
        }
        break;
    case JOB_SIGNATURE:
        if (wani_active(s)) {
            session_display_menu_or_notice(
                s, r->service_number ? DISPLAY_WANI_SIGNATURE_AUTO : DISPLAY_WANI_SIGNATURE_MANUAL,
                NULL);
        } else if (r->service_number) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_AUTO, NULL);
        } else {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_SIGNATURE_MANUAL, NULL);
        }
        session_impl_queue_text(s, r->draft_body);
        break;
    case JOB_PFILE_APPEND:
    case JOB_PFILE_MAIL:
        if (projection.content &&
            (projection.content->kind == 2 || projection.content->state == ARTICLE_VISIBLE)) {
            mmm_pfile_append(s, projection.body, projection.content->size);
        } else {
            session_display_menu_or_notice(s, DISPLAY_DIALOG_MAIL_UNAVAILABLE, NULL);
        }
        break;
    default:
        return 0;
    }
    return 1;
}

/** Render the notice before switching the connection to binary mode. */
static void transfer_result(Session *s, const OperationResult *r) {
    MmmUi *m = mmm_state(s);
    s->connection.zmodem_start = 0;
    if (r->binary_enter) {
        DisplayScreen ready = session_display_transfer_ready(
            TRANSFER_PROMPTS_MMM, s->connection.zmodem_receive, s->connection.zmodem_protocol);
        char text[1024];
        int rendered = session_display_render_transfer(s, ready, NULL, text, sizeof(text));
        s->connection.zmodem = 1;
        session_impl_queue_text(s,
                                rendered ? text : message_text(m->language, MSG_MENU_UNAVAILABLE));
    }
}

/* WWIV owns PDS rendering but still shares mail rendering. NET-COCK and VS
 * remember the selected item after the shared handler has consumed the page. */
static void mail_or_file_result(Session *s, MmmJob job, const OperationResult *r,
                                SessionResultView projection) {
    if (job == JOB_MAIL) {
        mmm_mail_result(s, r, projection);
        if (wwiv_active(s)) {
            wwiv_result(s, job, r, projection);
        }
        if (wani_active(s)) {
            wani_result(s, job, r, projection);
        }
    } else if (wwiv_active(s)) {
        wwiv_pds_result(s, job, r, projection);
    } else {
        mmm_file_result(s, r, projection.page, job == JOB_FILE_ADD);
    }
    if (net_cock_active(s)) {
        net_cock_result(s, job, r, projection);
    }
    if (vs_active(s)) {
        vs_result(s, job, r, projection);
    }
}

static int handle_service_result(Session *s, MmmJob job, const OperationResult *r,
                                 SessionResultView projection, uint64_t now) {
    MmmUi *m = mmm_state(s);
    const OperationPage *page = projection.page;
    switch (job) {
    case JOB_MANAGE:
        if (!page || !session_display_activity_page(s, page)) {
            mmm_manage_result(s, r->text);
        }
        break;
    case JOB_MAIL:
    case JOB_FILES:
    case JOB_FILE_ADD:
        mail_or_file_result(s, job, r, projection);
        break;
    case JOB_MAIL_BATCH:
        mmm_mail_batch_result(s, &r->feedback);
        break;
    case JOB_FILE_UNLOCK:
        mmm_file_enter(s, m->requested_path);
        break;
    case JOB_CHAT:
        mmm_chat_result(s, r, now);
        break;
    case JOB_PREF:
        apply_preferences(s, r);
        mmm_settings_summary(s);
        break;
    case JOB_PROFILE:
        mmm_render_profile(s, page);
        break;
    case JOB_GAME:
        door_result(s, r, page);
        break;
    case JOB_TRANSFER:
        transfer_result(s, r);
        break;
    default:
        return 0;
    }
    return 1;
}

void mmm_map_article_page(MmmUi *m, const ArticlePage *page, DisplayListRow *rows) {
    _Static_assert(sizeof(m->rows) / sizeof(m->rows[0]) >=
                       sizeof(page->rows) / sizeof(page->rows[0]),
                   "article navigation must fit a full page");
    _Static_assert(DISPLAY_LIST_MAX >= sizeof(page->rows) / sizeof(page->rows[0]),
                   "numbered rows must fit a full page");
    m->row_count = page->count;
    for (unsigned i = 0; i < page->count; i++) {
        m->rows[i] = page->rows[i].id;
        if (rows) {
            rows[i] = (DisplayListRow){.article = &page->rows[i], .number = i + 1};
        }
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

static int handle_scan_result(Session *s, MmmJob job, const OperationResult *r,
                              const OperationPage *page) {
    MmmUi *m = mmm_state(s);
    switch (job) {
    case JOB_SEQUENCE: {
        const DisplayMenuView view = {
            .reading = {.sequence_at = m->sequence_override ? m->session_since : r->since,
                        .session_sequence = m->sequence_override}};
        session_display_menu_or_notice(s, DISPLAY_SCAN_SEQUENCE_NOTICE, &view);
        break;
    }
    case JOB_NEW_BEGIN:
        if (page && page->kind == OPERATION_PAGE_MMM_SCANLIST) {
            begin_new(s, r, &page->data.mmm_scanlist);
        }
        break;
    case JOB_NEW_PAGE:
        if (page && page->kind == OPERATION_PAGE_ARTICLES) {
            news_page(s, &page->data.articles);
        }
        break;
    case JOB_OPEN_WINDOW:
        m->new_since = m->sequence_override ? m->session_since : r->since;
        m->new_until = r->until;
        if (m->stream_is_board) {
            m->screen = NEW_SCREEN;
            m->new_since = 0;
            m->scan.custom = 0;
            m->row_count = m->stream_at = m->stream_next = m->stream_seen = 0;
            mmm_new_page(s, 0);
        } else {
            mmm_open_page(s, 0);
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

/**
 * Each handler returns true for its own jobs, even when the projected page is absent.
 * Only unclaimed jobs reach the dialect-specific adapters. Prompting stays with the caller.
 */
static void successful_operation(Session *s, MmmJob job, const OperationResult *r,
                                 SessionResultView projection, uint64_t now) {
    switch (job) {
    case JOB_AUTH:
        session_display_menu_or_notice(s, DISPLAY_DIALOG_APPLICATION_RECEIVED, NULL);
        return;
    case JOB_OFF:
        if (r->feedback.checkpoint_saved) {
            session_core_close(&s->core);
        }
        return;
    case JOB_READ:
    case JOB_OPEN_READ:
    case JOB_NEW_READ:
    case JOB_STREAM_READ:
        article_result(s, job, projection);
        return;
    default:
        break;
    }
    if (handle_board_result(s, job, r, projection)) {
        return;
    }
    if (handle_scan_result(s, job, r, projection.page)) {
        return;
    }
    if (big_model_active(s) && big_model_catalog_result(s, job, r, projection.page)) {
        return;
    }
    if (ktbbs_active(s) && ktbbs_catalog_result(s, job, projection.page)) {
        return;
    }
    if (handle_composition_result(s, job, r, projection)) {
        return;
    }
    if (handle_personal_result(s, job, r, projection)) {
        return;
    }
    if (handle_service_result(s, job, r, projection, now)) {
        return;
    }
    dialect_result(s, job, r, projection);
}

void mmm_result(Session *s, const OperationResult *r, SessionResultView projection, uint64_t now,
                int cancelled) {
    (void)cancelled;
    MmmUi *m = mmm_state(s);
    MmmJob job = m->job;
    m->job = JOB_NONE;
    if (vs_active(s) && vs_scan_cancelled(s)) {
        mmm_prompt(s);
        return;
    }
    if (job == JOB_NONE && session_topic_result(s, r)) {
        return;
    }
    if (job == JOB_CONFERENCE) {
        if (r->page.kind == OPERATION_PAGE_CONFERENCE) {
            mmm_conference_result(s, &r->page.data.conference);
        } else {
            m->conference_automatic = 0;
            session_display_menu_or_notice(s, DISPLAY_GUIDE_CONFERENCE_UNAVAILABLE, NULL);
        }
        mmm_prompt(s);
        return;
    }
    if (r->auth > 0 && projection.status == SESSION_RESULT_OK) {
        signed_in(s, r);
        return;
    }
    if (job == JOB_AUTH && r->registration.status != REG_NONE) {
        session_display_registration(s, &r->registration);
        mmm_prompt(s);
        return;
    }
    if (projection.status != SESSION_RESULT_OK) {
        failed_operation(s, job, r, projection);
        return;
    }
    if (r->feedback.ui_profile_saved) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_UI_SAVED, NULL);
    }
    successful_operation(s, job, r, projection, now);
    mmm_prompt(s);
}
