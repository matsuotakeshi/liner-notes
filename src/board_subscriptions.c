/* Keep both historical INSERT forms. The worker serializes access to this connection. */
#include "board_subscriptions.h"
#include "board_feature_store.h"
#include <string.h>

typedef struct {
    const char *add;
    const char *remove;
    const char *contains;
    const char *list;
} SubscriptionSql;

static const SubscriptionSql wani = {
    .add =
        "INSERT INTO wani_subscriptions(user,board) SELECT ?1,?2 "
        "WHERE (SELECT count(*) FROM wani_subscriptions WHERE user=?1)<64 ON CONFLICT DO NOTHING",
    .remove = "DELETE FROM wani_subscriptions WHERE user=?1 AND board=?2",
    .contains = "SELECT 1 FROM wani_subscriptions WHERE user=? AND board=?",
    .list = "SELECT board FROM wani_subscriptions WHERE user=? ORDER BY board"};

static const SubscriptionSql net_cock = {
    .add =
        "INSERT INTO net_cock_subscriptions SELECT ?1,?2 WHERE"
        " (SELECT count(*) FROM net_cock_subscriptions WHERE user=?1)<64 OR"
        " EXISTS(SELECT 1 FROM net_cock_subscriptions WHERE user=?1 AND board=?2) ON CONFLICT DO NOTHING",
    .remove = "DELETE FROM net_cock_subscriptions WHERE user=? AND board=?",
    .contains = "SELECT 1 FROM net_cock_subscriptions WHERE user=? AND board=?",
    .list = "SELECT board FROM net_cock_subscriptions WHERE user=? ORDER BY board"};

static const SubscriptionSql *statements(BoardSubscriptionProfile profile) {
    switch (profile) {
    case SUBSCRIPTIONS_WANI:
        return &wani;
    case SUBSCRIPTIONS_NET_COCK:
        return &net_cock;
    }
    return NULL;
}

static int bind_subscription(sqlite3_stmt *s, uint32_t user, uint32_t board) {
    return s && sqlite3_bind_int64(s, 1, user) == SQLITE_OK &&
           sqlite3_bind_int64(s, 2, board) == SQLITE_OK;
}

int board_subscription_save(BoardSubscriptionProfile profile, uint32_t user, uint32_t board,
                            int subscribe) {
    const SubscriptionSql *sql = statements(profile);
    if (!sql) {
        return 0;
    }
    sqlite3_stmt *s = feature_stmt(subscribe ? sql->add : sql->remove);
    int ok = bind_subscription(s, user, board) && sqlite3_step(s) == SQLITE_DONE;
    if (ok && subscribe && !sqlite3_changes(sqlite3_db_handle(s))) {
        /* No insert may mean a duplicate or the 65th distinct board. */
        sqlite3_finalize(s);
        s = feature_stmt(sql->contains);
        ok = bind_subscription(s, user, board) && sqlite3_step(s) == SQLITE_ROW;
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

int board_subscription_list(BoardSubscriptionProfile profile, const ArticleActor *actor,
                            BoardResult *result) {
    const SubscriptionSql *sql = statements(profile);
    if (!sql) {
        return 0;
    }
    MmmScanList list = {.custom = 1};
    sqlite3_stmt *s = feature_stmt(sql->list);
    if (!s || sqlite3_bind_int64(s, 1, actor->user) != SQLITE_OK) {
        sqlite3_finalize(s);
        return 0;
    }
    int rc;
    while ((rc = sqlite3_step(s)) == SQLITE_ROW) {
        uint32_t board = (uint32_t)sqlite3_column_int64(s, 0);
        ArticleBoardEntry entry;
        ArticleOutcome outcome = article_enter_board(actor, board, &entry);
        if (outcome == ARTICLE_BOARD_DENIED ||
            (outcome == ARTICLE_OK && (entry.password_board || entry.menu))) {
            continue;
        }
        if (outcome != ARTICLE_OK || list.count == MMM_SCAN_MAX) {
            rc = SQLITE_ERROR;
            break;
        }
        MmmScanBoard *row = &list.rows[list.count++];
        row->board = board;
        memcpy(row->title, entry.title, sizeof(row->title));
    }
    if (rc == SQLITE_DONE) {
        OPERATION_PAGE(result, MMM_SCANLIST, mmm_scanlist, list);
    }
    return sqlite3_finalize(s) == SQLITE_OK && rc == SQLITE_DONE;
}

int board_subscription_status(uint32_t user, uint32_t board, const ArticleBoardEntry *entry,
                              BoardResult *result) {
    sqlite3_stmt *s = feature_stmt(net_cock.contains);
    int rc = bind_subscription(s, user, board) ? sqlite3_step(s) : SQLITE_ERROR;
    int ok = rc == SQLITE_DONE || rc == SQLITE_ROW;
    if (ok) {
        result->service_number = board;
        result->service_next = rc == SQLITE_ROW;
        strcpy(result->service_text, entry->title);
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}
