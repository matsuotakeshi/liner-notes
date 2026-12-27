/* Keep both historical INSERT forms. The worker serializes access to this connection. */
#include "board_subscriptions.h"
#include "board_feature_store.h"
#include "wani_core.h"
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

/* Both lookups distinguish a missing row from failure, but their defaults differ.
 * The caller always finalizes the statement, including a failed step. */
static int read_mode(sqlite3_stmt *s, uint32_t *mode) {
    if (!s) {
        return SQLITE_ERROR;
    }
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        *mode = (uint32_t)sqlite3_column_int(s, 0);
    }
    return rc;
}

int board_wani_view_get(uint32_t board, uint32_t *mode) {
    const char *sql =
        "SELECT mode FROM wani_board_views WHERE board=? OR board=0 ORDER BY board DESC LIMIT 1";
    sqlite3_stmt *s = feature_key_stmt(sql, board);
    int rc = read_mode(s, mode);
    if (rc == SQLITE_DONE) {
        *mode = WANI_VIEW_MNOTES;
    }
    int ok = rc == SQLITE_DONE ||
             (rc == SQLITE_ROW && (*mode == WANI_VIEW_FLAT || *mode == WANI_VIEW_MNOTES));
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

int board_wani_view_save(uint32_t board, int mode) {
    if (mode < WANI_VIEW_DEFAULT || mode > WANI_VIEW_MNOTES) {
        return 0;
    }
    const char *sql =
        mode
            ? "INSERT INTO wani_board_views VALUES(?1,?2) ON CONFLICT(board) DO UPDATE SET mode=excluded.mode"
            : "DELETE FROM wani_board_views WHERE board=?1";
    sqlite3_stmt *s = feature_key_stmt(sql, board);
    int ok = s && (!mode || sqlite3_bind_int(s, 2, mode) == SQLITE_OK) &&
             sqlite3_step(s) == SQLITE_DONE;
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

int board_net_mode_get(uint32_t user, uint32_t *mode) {
    sqlite3_stmt *s = feature_key_stmt("SELECT mode FROM net_cock_mode WHERE user=?", user);
    int rc = read_mode(s, mode);
    return sqlite3_finalize(s) == SQLITE_OK && (rc == SQLITE_ROW || rc == SQLITE_DONE);
}

int board_net_mode_save(uint32_t user, uint32_t mode, uint32_t *saved) {
    if (mode > 1) {
        return 0;
    }
    const char *sql =
        "INSERT INTO net_cock_mode VALUES(?,?) ON CONFLICT(user) DO UPDATE SET mode=excluded.mode";
    sqlite3_stmt *s = feature_key_stmt(sql, user);
    int ok = s && sqlite3_bind_int64(s, 2, mode) == SQLITE_OK && sqlite3_step(s) == SQLITE_DONE;
    if (ok) {
        *saved = mode;
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}

static sqlite3_stmt *subscription_stmt(const char *sql, uint32_t user, uint32_t board) {
    sqlite3_stmt *s = feature_key_stmt(sql, user);
    if (s && sqlite3_bind_int64(s, 2, board) != SQLITE_OK) {
        sqlite3_finalize(s);
        return NULL;
    }
    return s;
}

int board_subscription_save(BoardSubscriptionProfile profile, uint32_t user, uint32_t board,
                            int subscribe) {
    const SubscriptionSql *sql = statements(profile);
    if (!sql) {
        return 0;
    }
    sqlite3_stmt *s = subscription_stmt(subscribe ? sql->add : sql->remove, user, board);
    int ok = s && sqlite3_step(s) == SQLITE_DONE;
    if (ok && subscribe && !sqlite3_changes(sqlite3_db_handle(s))) {
        /* No insert may mean a duplicate or the 65th distinct board. */
        sqlite3_finalize(s);
        s = subscription_stmt(sql->contains, user, board);
        ok = s && sqlite3_step(s) == SQLITE_ROW;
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
    sqlite3_stmt *s = feature_key_stmt(sql->list, actor->user);
    if (!s) {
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
    sqlite3_stmt *s = subscription_stmt(net_cock.contains, user, board);
    int rc = s ? sqlite3_step(s) : SQLITE_ERROR;
    int ok = rc == SQLITE_DONE || rc == SQLITE_ROW;
    if (ok) {
        result->service_number = board;
        result->service_next = rc == SQLITE_ROW;
        strcpy(result->service_text, entry->title);
    }
    return sqlite3_finalize(s) == SQLITE_OK && ok;
}
