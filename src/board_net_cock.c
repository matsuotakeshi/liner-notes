#define _POSIX_C_SOURCE 200809L
#include "board_traversal.h"
#include "board_subscriptions.h"
#include "board_request.h"
#include "board_feature_store.h"
#include "catalog.h"
#include <string.h>
#include "net_cock_core.h"

static void configure_mode(const BoardRequest *q, BoardResult *r) {
    sqlite3_stmt *s = NULL;
    int ok = 0;
    if (q->action == NET_MODE) {
        s = feature_stmt("SELECT mode FROM net_cock_mode WHERE user=?");
        int rc =
            s && sqlite3_bind_int64(s, 1, q->user) == SQLITE_OK ? sqlite3_step(s) : SQLITE_ERROR;
        if (rc == SQLITE_ROW) {
            r->service_number = (uint32_t)sqlite3_column_int(s, 0);
        }
        ok = rc == SQLITE_ROW || rc == SQLITE_DONE;
    } else if (q->action == NET_SET_MODE && q->number <= 1) {
        s = feature_stmt(
            "INSERT INTO net_cock_mode VALUES(?,?) ON CONFLICT(user) DO UPDATE SET mode=excluded.mode");
        ok = s && sqlite3_bind_int64(s, 1, q->user) == SQLITE_OK &&
             sqlite3_bind_int64(s, 2, q->number) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE;
        if (ok) {
            r->service_number = q->number;
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK || !ok) {
        r->feedback.failed = 1;
    }
}

static void next_subscription(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    ArticleOutcome outcome;
    uint32_t board = q->number;
    ArticleBoardEntry entry;
    if (board > CATALOG_MAX) {
        r->feedback.failed = 1;
        return;
    }
    for (board++; board <= CATALOG_MAX; board++) {
        if (!catalog_exists(board)) {
            continue;
        }
        outcome = article_enter_board(actor, board, &entry);
        if (outcome == ARTICLE_BOARD_DENIED ||
            (outcome == ARTICLE_OK && (entry.password_board || entry.menu))) {
            continue;
        }
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
            return;
        }
        break;
    }
    if (board > CATALOG_MAX) {
        return;
    }
    if (!board_subscription_status(q->user, board, &entry, r)) {
        r->feedback.failed = 1;
    }
}

void board_net_cock_execute(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome outcome = ARTICLE_OK;
    r->service_action = q->action;
    if (q->action == NET_HEADER) {
        ArticleView view;
        outcome = article_header(&actor, q->board, q->number, &view);
        if (outcome == ARTICLE_OK && view.state == ARTICLE_VISIBLE) {
            OperationContent *content = &r->content;
            content->kind = 1;
            content->state = view.state;
            content->id = view.id;
            content->parent = view.parent;
            content->board = view.board;
            content->root = view.root;
            content->at = view.created;
            content->size = view.body_size;
            strcpy(content->author, view.author);
            strcpy(content->title, view.title);
        } else if (outcome == ARTICLE_OK) {
            outcome = ARTICLE_NOT_FOUND;
        }
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
        }
        return;
    }
    if (q->action == NET_LOOKUP) {
        outcome = article_board_named_folded(&actor, q->title, &r->service_number);
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
        }
        return;
    }
    if (q->action == NET_WITHDRAW) {
        outcome = article_net_withdraw(&actor, q->board, q->number, q->cursor == 1);
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
        }
        return;
    }
    MemberActor own = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberOutcome member = q->action == NET_MOVE
                               ? member_core_sequencer_set(&own, MEMBER_CHECK_NET_COCK, q->until)
                               : member_core_check_begin(&own, MEMBER_CHECK_NET_COCK, "", &window);
    if (member != MEMBER_CORE_OK) {
        board_member_result(member, r);
        return;
    }
    if (q->action == NET_MOVE) {
        return;
    }
    if (q->action == NET_SCAN_COMMIT) {
        member = member_core_check_commit(&own, MEMBER_CHECK_NET_COCK, "", q->until);
        if (member != MEMBER_CORE_OK) {
            board_member_result(member, r);
        }
        return;
    }
    if (q->action == NET_SCAN_WINDOW) {
        r->since = window.since;
        r->until = window.until;
    }
    if (q->action == NET_MODE || q->action == NET_SET_MODE) {
        configure_mode(q, r);
    } else if (q->action == NET_SUBSCRIBE && q->number && (q->scope == 0 || q->scope == 1)) {
        ArticleBoardEntry entry;
        outcome = article_enter_board(&actor, q->number, &entry);
        if (outcome != ARTICLE_OK || entry.password_board || entry.menu) {
            board_post_result(outcome == ARTICLE_OK ? ARTICLE_BOARD_DENIED : outcome, r);
            return;
        }
        if (!board_subscription_save(SUBSCRIPTIONS_NET_COCK, q->user, q->number, q->scope)) {
            r->feedback.failed = 1;
        }
    } else if (q->action == NET_SUBSCRIPTION_NEXT) {
        next_subscription(q, r, &actor);
    } else if (q->action == NET_SCANLIST || q->action == NET_SCAN_WINDOW) {
        if (!board_subscription_list(SUBSCRIPTIONS_NET_COCK, &actor, r)) {
            r->feedback.failed = 1;
        }
    } else {
        r->feedback.failed = 1;
    }
}
