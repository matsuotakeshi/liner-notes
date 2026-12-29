#define _POSIX_C_SOURCE 200809L
#include "board_traversal.h"
#include "board_subscriptions.h"
#include "board_request.h"
#include "board_article_pages.h"
#include "catalog.h"
#include <string.h>
#include "net_cock_core.h"

static void configure_mode(const BoardRequest *q, BoardResult *r) {
    int ok = 0;
    if (q->action == NET_MODE) {
        ok = board_net_mode_get(q->user, &r->service_number);
    } else if (q->action == NET_SET_MODE) {
        ok = board_net_mode_save(q->user, q->number, &r->service_number);
    }
    if (!ok) {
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
        outcome = board_scan_target(actor, board, &entry);
        if (outcome == ARTICLE_BOARD_DENIED) {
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

/** Header-only reading never publishes the metadata of a hidden article. */
static ArticleOutcome read_header(const BoardRequest *q, BoardResult *r,
                                  const ArticleActor *actor) {
    ArticleView view;
    ArticleOutcome outcome = article_header(actor, q->board, q->number, &view);
    if (outcome != ARTICLE_OK) {
        return outcome;
    }
    if (view.state != ARTICLE_VISIBLE) {
        return ARTICLE_NOT_FOUND;
    }
    board_reply_article_header(&r->content, &view);
    return ARTICLE_OK;
}

/** Explicit movement sets the sequencer directly. All other settings and
 * scan operations require a fresh member window, including scan completion. */
static void scan_settings(const BoardRequest *q, BoardResult *r, const ArticleActor *actor) {
    MemberActor own = {q->user, q->user_epoch};
    if (q->action == NET_MOVE) {
        MemberOutcome moved = member_core_sequencer_set(&own, MEMBER_CHECK_NET_COCK, q->until);
        board_member_failed(moved, r);
        return;
    }
    MemberCheckWindow window;
    MemberOutcome member = member_core_check_begin(&own, MEMBER_CHECK_NET_COCK, "", &window);
    if (board_member_failed(member, r)) {
        return;
    }
    if (q->action == NET_SCAN_COMMIT) {
        member = member_core_check_commit(&own, MEMBER_CHECK_NET_COCK, "", q->until);
        board_member_failed(member, r);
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
        ArticleOutcome outcome = board_scan_target(actor, q->number, &entry);
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
            return;
        }
        if (!board_subscription_save(SUBSCRIPTIONS_NET_COCK, q->user, q->number, q->scope)) {
            r->feedback.failed = 1;
        }
    } else if (q->action == NET_SUBSCRIPTION_NEXT) {
        next_subscription(q, r, actor);
    } else if (q->action == NET_SCANLIST || q->action == NET_SCAN_WINDOW) {
        if (!board_subscription_list(SUBSCRIPTIONS_NET_COCK, actor, r)) {
            r->feedback.failed = 1;
        }
    } else {
        r->feedback.failed = 1;
    }
}

void board_net_cock_execute(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    r->service_action = q->action;
    ArticleOutcome outcome;
    if (q->action == NET_HEADER) {
        outcome = read_header(q, r, &actor);
    } else if (q->action == NET_LOOKUP) {
        outcome = article_board_named_folded(&actor, q->title, &r->service_number);
    } else if (q->action == NET_WITHDRAW) {
        outcome = article_net_withdraw(&actor, q->board, q->number, q->cursor == 1);
    } else {
        scan_settings(q, r, &actor);
        return;
    }
    if (outcome != ARTICLE_OK) {
        board_post_result(outcome, r);
    }
}
