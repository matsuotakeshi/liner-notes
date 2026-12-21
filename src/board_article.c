#define _POSIX_C_SOURCE 200809L
#include "board_article.h"
#include "board_article_pages.h"
#include "board_request.h"
#include "article_core.h"
#include "article_repository.h"
#include "board_policy.h"
#include "catalog.h"
#include "content_limits.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

/* The grants belong to this job. Core rechecks the actor and the target board. */
static ArticleActor article_actor(const BoardRequest *q) {
    return (ArticleActor){.user = q->user, .epoch = q->user_epoch, .board_grants = q->board_grants};
}

/* Membership alone never authorizes a read. The worker owns the snapshot. */
static int article_on_board(uint32_t id, uint32_t board) {
    ArticleMetadata item;
    return article_repository_find(id, &item) && item.board == board;
}

static const char article_storage_error[] = "ERR article storage\r\n";

/* A read must not turn a missing article into the posting error "no parent".
 * Share only the outcomes that carry the same text and revocation effect. */
static void listing_error(ArticleOutcome result, BoardResult *r, const char *fallback) {
    switch (result) {
    case ARTICLE_REVOKED:
    case ARTICLE_BOARD_DENIED:
    case ARTICLE_MEMBER_STORAGE:
    case ARTICLE_MODERATION_STORAGE:
    case ARTICLE_POLICY_STORAGE:
    case ARTICLE_EXTRAS_STORAGE:
        board_post_result(result, r);
        break;
    default:
        board_fail(r, fallback);
        break;
    }
}

static void navigation_error(ArticleOutcome result, BoardResult *r) {
    if (result == ARTICLE_NOT_FOUND) {
        board_fail(r, "ERR no article\r\n");
    } else {
        listing_error(result, r, article_storage_error);
    }
}

/* NOTES has a distinct fallback for failures other than read-state storage. */
static void read_state_error(ArticleOutcome result, BoardResult *r, const char *fallback) {
    if (result == ARTICLE_READ_STATE_STORAGE) {
        board_fail(r, "ERR read-state storage\r\n");
    } else if (result == ARTICLE_LOGIN_REQUIRED) {
        board_post_result(result, r);
    } else {
        listing_error(result, r, fallback);
    }
}

static void display_article_page(const BoardRequest *q, BoardResult *r, int search) {
    ArticleActor actor = article_actor(q);
    ArticlePage page;
    ArticleOutcome result = search ? article_search(&actor, q->board, q->cursor, q->title, &page)
                                   : article_list(&actor, q->board, q->number, &page);
    if (result != ARTICLE_OK) {
        if (result == ARTICLE_INVALID_QUERY) {
            board_fail(r, "ERR search query\r\n");
        } else if (result == ARTICLE_INVALID_CURSOR) {
            board_fail(r, "ERR search cursor\r\n");
        } else {
            listing_error(result, r, article_storage_error);
        }
        return;
    }
    board_reply_articles(r, &page, q, search ? BOARD_PAGE_SEARCH : BOARD_PAGE_LIST);
}

static void display_article_tree(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleTreePage page;
    ArticleOutcome result = article_tree(&actor, q->board, q->number, q->cursor, &page);
    if (result != ARTICLE_OK) {
        if (result == ARTICLE_INVALID_CURSOR) {
            board_fail(r, "ERR tree cursor\r\n");
        } else {
            navigation_error(result, r);
        }
        return;
    }
    board_reply_tree(r, &page);
}

static void display_article_notes(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleNotesPage page;
    ArticleOutcome result = article_notes(&actor, q->board, q->number, q->notes_unread, &page);
    if (result != ARTICLE_OK) {
        read_state_error(result, r, "ERR storage unavailable\r\n");
        return;
    }
    board_reply_notes(r, &page, q->notes_unread);
}

static void display_article(const BoardRequest *q, uint32_t id, BoardResult *r, int inspect) {
    ArticleActor actor = article_actor(q);
    ArticleView view;
    /* Reuse an existing worker-owned buffer; do not add a full-body allocation.
     * Retain the body only for successful structured reads. */
    ArticleOutcome result =
        article_read(&actor, id, inspect, &view, r->draft_body, sizeof(r->draft_body));
    if (result != ARTICLE_OK) {
        r->selected = 0;
        board_article_failure(r, BOARD_TARGET_READ, result);
    } else {
        r->selected = view.id;
        if (view.state == ARTICLE_VISIBLE) {
            r->feedback.article_access = 'R';
            r->feedback.article_access_id = view.id;
        }
        board_reply_article_body(r, &view);
    }
    if (!q->structured || result != ARTICLE_OK) {
        OPENSSL_cleanse(r->draft_body, sizeof(r->draft_body));
    }
}

static void unread_error(ArticleOutcome status, BoardResult *r) {
    if (status == ARTICLE_HIDDEN) {
        board_post_result(status, r);
    } else if (status == ARTICLE_NOT_FOUND) {
        board_fail(r, "ERR no article\r\n");
    } else {
        read_state_error(status, r, article_storage_error);
    }
}

/* Only explicit SEEN and UNSEEN requests change the member's read state.
 * Keep the legacy visibility rejection before Core checks the actor. */
static void mark_article(const BoardRequest *q, BoardResult *r) {
    if (q->number && article_repository_unavailable(q->number)) {
        board_fail(r, "ERR article hidden\r\n");
        return;
    }
    ArticleActor actor = article_actor(q);
    int seen = q->op == 's';
    ArticleOutcome status = article_mark_seen(&actor, q->board, q->number, seen);
    if (status != ARTICLE_OK) {
        unread_error(status, r);
        return;
    }
    r->feedback.seen = seen;
    snprintf(r->text, sizeof(r->text), "%s %u\r\n", seen ? "SEEN" : "UNSEEN", q->number);
}

static void read_unread_articles(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleUnreadPage page;
    ArticleOutcome status = article_unread(&actor, q->board, q->number, q->cursor, &page);
    if (status != ARTICLE_OK) {
        unread_error(status, r);
        return;
    }
    /* The list cursor affects rows only. NEW uses the first unread ID
     * across the full scope, even when the requested page is empty. */
    if (q->op == 'v') {
        board_reply_unread(r, &page);
    } else if (page.first) {
        display_article(q, page.first, r, 0);
    } else {
        strcpy(r->text, "NO UNREAD\r\n");
    }
}

static void change_article(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleOutcome result = q->action == EXTRA_WITHDRAW
                                ? article_withdraw(&actor, q->board, q->number, q->cursor == 1)
                                : article_retitle(&actor, q->board, q->number, q->title);
    if (result == ARTICLE_OK) {
        snprintf(r->text, sizeof(r->text),
                 q->action == EXTRA_WITHDRAW ? "WITHDRAW SAVED %u\r\n" : "RETITLED %u\r\n",
                 q->number);
    } else if (result == ARTICLE_CONFIRM) {
        snprintf(r->text, sizeof(r->text), "WITHDRAW CONFIRM %u\r\n", q->number);
    } else {
        board_article_failure(r, BOARD_TARGET_EDIT, result);
    }
}

static void article_query_error(BoardResult *r, ArticleOutcome result, const char *syntax) {
    if (result == ARTICLE_INVALID_QUERY || result == ARTICLE_INVALID_CURSOR) {
        board_fail(r, syntax);
    } else {
        listing_error(result, r, article_storage_error);
    }
}

static void list_article_news(const BoardRequest *q, BoardResult *r) {
    uint64_t since;
    if (!board_request_since(q, &since) || q->cursor > CONTENT_ID_MAX + 1 ||
        (q->scope < 0 || q->scope > 2)) {
        board_fail(r, "ERR extended syntax\r\n");
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticlePage page;
    ArticleOutcome result =
        article_news(&actor, q->board, (ArticleScope)q->scope, q->cursor, since, q->until, &page);
    if (result != ARTICLE_OK) {
        article_query_error(r, result, "ERR extended syntax\r\n");
        return;
    }
    board_reply_articles(r, &page, q, BOARD_PAGE_NEWS);
}

/* FIND and SCAN borrow the same filter for one synchronous Core call. */
static ArticleFilter article_filter(const BoardRequest *q) {
    return (ArticleFilter){.board = q->board,
                           .scope = (ArticleScope)q->scope,
                           .author = q->username,
                           .query = q->title};
}

static void find_articles(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleFilter filter = article_filter(q);
    ArticlePage page;
    ArticleOutcome status = article_find(&actor, &filter, q->cursor, &page);
    if (status != ARTICLE_OK) {
        article_query_error(r, status, "ERR find syntax\r\n");
        return;
    }
    board_reply_articles(r, &page, q, BOARD_PAGE_FIND);
}

/* The destination is known before the body is fetched. Preserve that
 * routing even if the second Core lookup fails, without selecting an ID. */
static void display_direct_article(const BoardRequest *q, BoardResult *r, uint32_t board,
                                   uint32_t id) {
    display_article(q, id, r, 0);
    r->board = board;
    r->direct = 1;
}

static void scan_article(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleFilter filter = article_filter(q);
    ArticleScan scan;
    ArticleOutcome status = article_scan(&actor, &filter, q->cursor, q->descending, &scan);
    if (status != ARTICLE_OK) {
        article_query_error(r, status, "ERR find syntax\r\n");
        return;
    }
    r->sequence = 1;
    if (!scan.article.id) {
        strcpy(r->text, "SCAN END\r\n");
        return;
    }
    display_direct_article(q, r, scan.article.board, scan.article.id);
    r->sequence_next = scan.next;
}

static void read_direct_article(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleDirectScope scope = q->scope == 2 ? ARTICLE_DIRECT_THREAD
                               : q->scope    ? ARTICLE_DIRECT_BOARD
                                             : ARTICLE_DIRECT_ANY;
    uint32_t board;
    ArticleOutcome status =
        article_direct_board(&actor, q->number, scope, q->board, q->cursor, &board);
    if (status != ARTICLE_OK) {
        board_article_failure(r, BOARD_TARGET_READ, status);
        return;
    }
    display_direct_article(q, r, board, q->number);
}

static void show_board_info(const BoardRequest *q, BoardResult *r) {
    uint32_t b = q->number ? q->number : q->board;
    ArticleActor actor = article_actor(q);
    ArticleBoardInfo info;
    char information[BOARD_INFO_MAX + 1];
    ArticleOutcome result = article_board_info(&actor, b, &info, information, sizeof(information));
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    snprintf(r->text, sizeof(r->text), "INFO %u %s\r\nDESCRIPTION %s\r\n%sEND INFO\r\n", info.id,
             info.title, info.description, information);
}

int board_article_extra(const BoardRequest *q, BoardResult *r) {
    switch (q->action) {
    case EXTRA_WITHDRAW:
    case EXTRA_RETITLE:
        change_article(q, r);
        return 1;
    case EXTRA_FIND:
        find_articles(q, r);
        return 1;
    case EXTRA_SCAN:
        scan_article(q, r);
        return 1;
    case EXTRA_DIRECT:
        read_direct_article(q, r);
        return 1;
    case EXTRA_BOARD_INFO:
        show_board_info(q, r);
        return 1;
    case EXTRA_NEWS:
        list_article_news(q, r);
        return 1;
    default:
        return 0;
    }
}

static void list_article_audit(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleAuditPage page;
    ArticleOutcome result = article_audit(&actor, q->board, q->number, q->audit_article,
                                          q->audit_actor, q->title, &page);
    if (result != ARTICLE_OK) {
        if (result == ARTICLE_INVALID_QUERY) {
            board_fail(r, "ERR audit filter\r\n");
        } else if (result == ARTICLE_INVALID_CURSOR) {
            board_fail(r, "ERR audit cursor\r\n");
        } else {
            board_post_result(result, r);
        }
        return;
    }
    board_reply_article_audit(r, &page);
}

static void list_boards(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleBoardsPage page;
    ArticleOutcome result = article_boards(&actor, q->number, q->action == 'C', &page);
    if (result != ARTICLE_OK) {
        read_state_error(result, r, article_storage_error);
        return;
    }
    board_reply_boards(r, &page, q->action == 'T');
}

static void select_board(BoardResult *r, uint32_t id, const char *title) {
    r->board = id;
    snprintf(r->text, sizeof(r->text), "BOARD %u %.80s\r\n", id, title);
}

/* NEXTBOARD selects a readable board without opening its entry menu. */
static void next_board(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleBoardRow next;
    ArticleOutcome result = article_next_board(&actor, q->board, &next);
    if (result != ARTICLE_OK) {
        read_state_error(result, r, article_storage_error);
        return;
    }
    if (!next.id) {
        strcpy(r->text, "NEXTBOARD NONE\r\n");
        return;
    }
    select_board(r, next.id, next.title);
}

static void enter_board(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleBoardEntry entry;
    ArticleOutcome result = article_enter_board(&actor, q->number, &entry);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (entry.password_board) {
        if (q->action == 't') {
            board_fail(r, "ERR try later\r\n");
            return;
        }
        r->service_action = '1';
        r->service_number = entry.id;
        r->board_grant = entry.password_board;
        strcpy(r->text, "BOARD PASSWORD\r\n");
        return;
    }
    select_board(r, entry.id, entry.title);
    r->board_has_children = entry.has_children;
    if (entry.menu) {
        r->service_action = '7';
    }
    if (q->structured) {
        snprintf(r->service_text, sizeof(r->service_text), "%s", entry.title);
    }
}

/* Keep the storage revision returned on deletion private. A status query
 * with no saved copy returns zero even when a previous copy was deleted. */
static void draft_revision_request(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    uint32_t revision = 0;
    ArticleOutcome result;
    if (q->op == 'd') {
        result = article_draft_status(&actor, &revision);
    } else if (q->op == 'X') {
        result = article_draft_remove(&actor, q->cursor, &revision);
    } else {
        result = article_draft_save(&actor, q->board, q->number, q->title, q->body, q->cursor,
                                    &revision);
    }
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->op == 'X') {
        strcpy(r->text, "DRAFT REMOVED\r\n");
        return;
    }
    r->draft_revision = revision;
    if (q->op == 'd' && !revision) {
        strcpy(r->text, "DRAFT NONE\r\n");
        return;
    }
    snprintf(r->text, sizeof(r->text), "DRAFT STORED %u\r\n", revision);
}

static void resume_draft(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleDraftView draft = {0};
    ArticleOutcome result =
        article_draft_resume(&actor, &draft, r->draft_body, sizeof(r->draft_body));
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    /* A saved draft can have an empty body. Only its revision signals presence. */
    if (!draft.revision) {
        strcpy(r->text, "DRAFT NONE\r\n");
        return;
    }
    r->draft_loaded = 1;
    r->draft_revision = draft.revision;
    r->draft_parent = draft.parent;
    r->board = draft.board;
    r->editing = 1;
    strcpy(r->draft_title, draft.title);
    strcpy(r->text, "DRAFT RESUMED\r\n");
}

/* Preparation grants no permission to post. It never needs a signature,
 * an article ID or an access record. */
static void prepare_article_editor(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = article_actor(q);
    ArticleOutcome result = article_prepare_post(&actor, q->board, q->number);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->action == '?') {
        r->service_action = 'E';
        r->service_number = q->number ? 2 : 1;
    } else {
        r->editing = 1;
        strcpy(r->text, "EDIT end with . or /CANCEL\r\n");
    }
}

static void post_article(const BoardRequest *q, BoardResult *r) {
    const char *body = board_signed_body(q, r);
    if (!body) {
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticleOutcome result =
        article_post(&actor, q->board, q->number, q->username, q->title, body, &r->selected);
    if (result != ARTICLE_OK) {
        board_post_result(result, r);
        return;
    }
    if (q->action == 'b') {
        r->board = q->board;
    }
    r->feedback.article_access = 'P';
    r->feedback.article_access_id = r->selected;
    snprintf(r->text, sizeof(r->text), "SAVED %u\r\n", r->selected);
}

static void moderate_article(const BoardRequest *q, BoardResult *r) {
    if (!article_on_board(q->number, q->board)) {
        board_fail(r, "ERR no article\r\n");
        return;
    }
    if (q->op == 'i') {
        display_article(q, q->number, r, 1);
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticleOutcome result = q->op == 'h' ? article_hide(&actor, q->board, q->number)
                                         : article_restore(&actor, q->board, q->number);
    if (result != ARTICLE_OK) {
        board_article_failure(r, BOARD_TARGET_MODERATION, result);
        return;
    }
    snprintf(r->text, sizeof(r->text), "%s %u\r\n", q->op == 'h' ? "HIDDEN SAVED" : "RESTORED",
             q->number);
}

static void navigate_article(const BoardRequest *q, BoardResult *r) {
    if (!q->number || q->number > article_repository_count()) {
        board_fail(r, "ERR no current article\r\n");
        return;
    }
    ArticleActor actor = article_actor(q);
    ArticleSummary target;
    ArticleDirection direction = q->op == 'U'   ? ARTICLE_PARENT
                                 : q->op == 'C' ? ARTICLE_CHILD
                                 : q->op == 'N' ? ARTICLE_NEXT
                                                : ARTICLE_PREVIOUS;
    ArticleOutcome result = q->scope && (direction == ARTICLE_NEXT || direction == ARTICLE_PREVIOUS)
                                ? article_flat_neighbour(&actor, q->board, q->number,
                                                         direction == ARTICLE_PREVIOUS, &target)
                                : article_navigate(&actor, q->board, q->number, direction, &target);
    if (result != ARTICLE_OK) {
        navigation_error(result, r);
        return;
    }
    if (!target.id) {
        board_fail(r, "ERR no neighbour\r\n");
        return;
    }
    display_article(q, target.id, r, 0);
}

static void dispatch_article(const BoardRequest *q, BoardResult *r) {
    if (!catalog_read(q->board, q->user)) {
        board_fail(r, "ERR board unavailable\r\n");
        return;
    }
    if (q->op == 'f') {
        display_article_page(q, r, 1);
        return;
    }
    if (q->op == 'e') {
        prepare_article_editor(q, r);
        return;
    }
    if (q->op == 'P') {
        post_article(q, r);
        return;
    }
    if (q->number && strchr("RUCNBTsunv", q->op) && !article_on_board(q->number, q->board)) {
        board_fail(r, "ERR no article\r\n");
        return;
    }
    if (strchr("hri", q->op)) {
        moderate_article(q, r);
        return;
    }
    if (q->op == 's' || q->op == 'u') {
        mark_article(q, r);
        return;
    }
    if (q->op == 'v' || q->op == 'n') {
        read_unread_articles(q, r);
        return;
    }
    if (q->op == 'R') {
        if (q->number == 0 || q->number > article_repository_count()) {
            board_fail(r, "ERR no article\r\n");
            return;
        }
        display_article(q, q->number, r, 0);
    } else if (q->op == 'U' || q->op == 'C' || q->op == 'N' || q->op == 'B') {
        navigate_article(q, r);
    } else if (q->op == 'T') {
        display_article_tree(q, r);
    } else if (q->op == 'O') {
        display_article_notes(q, r);
    } else {
        display_article_page(q, r, 0);
    }
}

void board_article_execute(const BoardRequest *q, BoardResult *r) {
    switch (q->op) {
    case 'A':
        list_article_audit(q, r);
        return;
    case 'b':
        list_boards(q, r);
        return;
    case 'J':
        next_board(q, r);
        return;
    case 'j':
        enter_board(q, r);
        return;
    case 'd':
    case 'w':
    case 'X':
        draft_revision_request(q, r);
        return;
    case 'o':
        resume_draft(q, r);
        return;
    default:
        dispatch_article(q, r);
    }
}
