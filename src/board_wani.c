#define _POSIX_C_SOURCE 200809L
#include "board_traversal.h"
#include "board_subscriptions.h"
#include "board_request.h"
#include "board_feature_store.h"
#include "catalog.h"
#include <string.h>
#include "members.h"
#include "moderation.h"
#include <stdio.h>
#include "wani_core.h"
#include "catalog_core.h"
#include "wani_bbs_input.h"

static int wani_pattern(const char *patterns, const char *name, uint32_t id) {
    char number[16];
    snprintf(number, sizeof(number), "#%u", id);
    while (*patterns) {
        patterns += strspn(patterns, " ,\t");
        size_t length = strcspn(patterns, " ,\t");
        if (!length || length > 80) {
            break;
        }
        char pattern[81];
        memcpy(pattern, patterns, length);
        pattern[length] = 0;
        if (wani_match(pattern, name) || (*pattern == '#' && !strcmp(pattern, number))) {
            return 1;
        }
        patterns += length;
    }
    return 0;
}

static void wani_queries(const BoardRequest *q, BoardResult *r) {
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    if (!q->user) {
        board_post_result(ARTICLE_LOGIN_REQUIRED, r);
        return;
    }
    if (q->action == WANI_BROWSE) {
        ArticlePage page;
        ArticleOutcome outcome;
        if (q->scope == 0) {
            outcome = article_browse_board(&actor, q->board, q->cursor, q->descending, &page);
        } else if (q->scope == 3) {
            outcome = article_news_filtered(&actor, q->board, ARTICLE_HERE, q->cursor, q->since,
                                            q->until, q->notes_unread, &page);
        } else if (q->scope == 1 && q->notes_unread) {
            ArticleNotesPage notes;
            outcome = article_notes_window(&actor, q->board, q->cursor, q->since, q->until, &notes);
            if (outcome == ARTICLE_OK) {
                memset(&page, 0, sizeof(page));
                page.next = notes.next;
                for (unsigned i = 0; i < notes.count; i++) {
                    page.rows[page.count] = notes.rows[i].summary;
                    page.rows[page.count].created = notes.rows[i].created;
                    memcpy(page.rows[page.count++].author, notes.rows[i].author,
                           sizeof(notes.rows[i].author));
                }
            }
        } else {
            outcome = article_browse_notes(&actor, q->board, q->scope == 2 ? q->number : 0,
                                           q->cursor, q->descending, q->notes_unread,
                                           *q->title ? q->title : NULL, &page);
        }
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
        } else {
            OPERATION_PAGE(r, ARTICLES, articles, page);
        }
        return;
    }
    MmmScanList list = {0};
    uint32_t prefix = 0;
    for (uint32_t id = 1; id <= CATALOG_MAX; id++) {
        if (!catalog_exists(id)) {
            continue;
        }
        ArticleBoardEntry entry;
        ArticleOutcome outcome = article_enter_board(&actor, id, &entry);
        if (outcome == ARTICLE_BOARD_DENIED) {
            continue;
        }
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
            return;
        }
        if (q->action == WANI_RESOLVE) {
            if (q->number && catalog_parent(id) != q->number) {
                continue;
            }
            if (wani_equal(entry.title, q->title)) {
                r->service_number = id;
                return;
            }
            const size_t n = strlen(q->title);
            if (!prefix && n >= 2 && n <= strlen(entry.title)) {
                char candidate[81];
                memcpy(candidate, entry.title, n);
                candidate[n] = 0;
                if (wani_equal(candidate, q->title)) {
                    prefix = id;
                }
            }
        } else if (!entry.menu && !entry.password_board &&
                   (!*q->title || wani_pattern(q->title, entry.title, id))) {
            if (list.count == MMM_SCAN_MAX) {
                board_post_result(ARTICLE_INVALID_QUERY, r);
                return;
            }
            MmmScanBoard *row = &list.rows[list.count++];
            row->board = id;
            memcpy(row->title, entry.title, sizeof(row->title));
        }
    }
    if (q->action == WANI_RESOLVE) {
        if (prefix) {
            r->service_number = prefix;
        } else {
            board_post_result(ARTICLE_BOARD_DENIED, r);
        }
    } else {
        OPERATION_PAGE(r, MMM_SCANLIST, mmm_scanlist, list);
    }
}

static void configure_view(const BoardRequest *q, BoardResult *r) {
    CatalogActor manager = {q->user, q->user_epoch};
    uint32_t board = q->number;
    sqlite3_stmt *s = NULL;
    int ok = 0;
    if (q->action == WANI_VIEW_SET) {
        CatalogOutcome permission =
            board ? catalog_core_manage(&manager, board) : catalog_core_admin(&manager);
        if (permission != CATALOG_CORE_OK) {
            if (permission == CATALOG_CORE_REVOKED) {
                r->revoked = 1;
            }
            r->feedback.failed = 1;
            return;
        }
        if (q->scope < WANI_VIEW_DEFAULT || q->scope > WANI_VIEW_MNOTES) {
            r->feedback.failed = 1;
            return;
        }
        const char *sql =
            q->scope
                ? "INSERT INTO wani_board_views VALUES(?1,?2) ON CONFLICT(board) DO UPDATE SET mode=excluded.mode"
                : "DELETE FROM wani_board_views WHERE board=?1";
        s = feature_stmt(sql);
        ok = s && sqlite3_bind_int64(s, 1, board) == SQLITE_OK &&
             (!q->scope || sqlite3_bind_int(s, 2, q->scope) == SQLITE_OK) &&
             sqlite3_step(s) == SQLITE_DONE;
    } else if (q->action == WANI_VIEW_GET) {
        s = feature_stmt(
            "SELECT mode FROM wani_board_views WHERE board=? OR board=0 ORDER BY board DESC LIMIT 1");
        int rc = s && sqlite3_bind_int64(s, 1, board) == SQLITE_OK ? sqlite3_step(s) : SQLITE_ERROR;
        if (rc == SQLITE_ROW) {
            r->service_number = (uint32_t)sqlite3_column_int(s, 0);
            ok = r->service_number == WANI_VIEW_FLAT || r->service_number == WANI_VIEW_MNOTES;
        } else if (rc == SQLITE_DONE) {
            r->service_number = WANI_VIEW_MNOTES;
            ok = 1;
        }
    }
    if (sqlite3_finalize(s) != SQLITE_OK || !ok) {
        r->feedback.failed = 1;
    }
}

static void configure_sequence(const BoardRequest *q, BoardResult *r) {
    MemberActor member = {q->user, q->user_epoch};
    MemberCheckWindow window;
    MemberOutcome outcome;
    if (q->action == WANI_SEQUENCE_GET) {
        outcome = member_core_check_begin(&member, MEMBER_CHECK_WANI, "", &window);
        if (outcome == MEMBER_CORE_OK) {
            r->since = window.since;
            r->until = window.until;
        }
    } else if (q->action == WANI_SEQUENCE_SET) {
        outcome = member_core_sequencer_set(&member, MEMBER_CHECK_WANI, q->until);
    } else {
        outcome = member_core_check_commit(&member, MEMBER_CHECK_WANI, "", q->until);
    }
    if (outcome != MEMBER_CORE_OK) {
        board_member_result(outcome, r);
    }
}

void board_wani_execute(const BoardRequest *q, BoardResult *r) {
    if (q->action >= WANI_BROWSE && q->action <= WANI_SCAN_TARGETS) {
        wani_queries(q, r);
        return;
    }
    ArticleActor article = {q->user, q->user_epoch, q->board_grants};
    if (q->action == WANI_WITHDRAW || q->action == WANI_RETITLE) {
        ArticleOutcome outcome = article_wani_change(&article, q->board, q->number, q->cursor == 1,
                                                     q->action == WANI_RETITLE ? q->title : NULL);
        if (outcome != ARTICLE_OK) {
            board_post_result(outcome, r);
        }
        return;
    }
    uint32_t board = q->number;
    ArticleBoardEntry entry;
    ArticleOutcome result = ARTICLE_OK;
    r->service_action = q->action;
    if (q->action == WANI_VIEW_GET || q->action == WANI_SUBSCRIBE ||
        q->action == WANI_UNSUBSCRIBE) {
        result = article_enter_board(&article, board, &entry);
        if (result == ARTICLE_OK && (entry.password_board || entry.menu)) {
            result = ARTICLE_BOARD_DENIED;
        }
        if (result != ARTICLE_OK) {
            board_post_result(result, r);
            return;
        }
    }
    if (q->action == WANI_VIEW_GET || q->action == WANI_VIEW_SET) {
        configure_view(q, r);
    } else if (q->action == WANI_SUBSCRIPTIONS) {
        if (!q->user || members_pending(q->user) || moderation_suspended(q->user) ||
            moderation_epoch(q->user) != q->user_epoch) {
            r->feedback.failed = 1;
            return;
        }
        if (!board_subscription_list(SUBSCRIPTIONS_WANI, &article, r)) {
            r->feedback.failed = 1;
        }
    } else if (q->action == WANI_SUBSCRIBE || q->action == WANI_UNSUBSCRIBE) {
        if (!q->user || !board_subscription_save(SUBSCRIPTIONS_WANI, q->user, board,
                                                 q->action == WANI_SUBSCRIBE)) {
            r->feedback.failed = 1;
        }
    } else if (q->action >= WANI_SEQUENCE_GET && q->action <= WANI_SEQUENCE_ADVANCE) {
        configure_sequence(q, r);
    } else {
        r->feedback.failed = 1;
    }
}
