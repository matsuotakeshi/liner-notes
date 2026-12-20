/* The board worker owns the settings connection. ACL and membership
 * changes use separate journals and can outlive a failed SQL transaction. */
#include "catalog_group_repository.h"
#include "board_feature_store.h"
#include "catalog.h"
#include "members.h"

typedef struct {
    uint32_t board;
    uint32_t actor;
    unsigned from;
    unsigned to;
} GroupMove;

int catalog_group_repository_ready(void) {
    return feature_ready();
}

/** Release the reader before either journal is updated. */
static int next_move(GroupMove *move) {
    sqlite3_stmt *s =
        feature_stmt("SELECT board,actor,source,destination FROM group_moves WHERE done=0 LIMIT 1");
    if (!s) {
        return SQLITE_ERROR;
    }
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        move->board = (uint32_t)sqlite3_column_int(s, 0);
        move->actor = (uint32_t)sqlite3_column_int(s, 1);
        move->from = (unsigned)sqlite3_column_int(s, 2);
        move->to = (unsigned)sqlite3_column_int(s, 3);
    }
    sqlite3_finalize(s);
    return rc;
}

static int move_delegation(const GroupMove *move) {
    sqlite3_stmt *s = feature_stmt(
        "INSERT OR IGNORE INTO delegated SELECT board,? FROM delegated WHERE board=? AND gid=?");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)move->to);
    sqlite3_bind_int(s, 2, (int)move->board);
    sqlite3_bind_int(s, 3, (int)move->from);
    int rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (rc != SQLITE_DONE) {
        return 0;
    }

    s = feature_stmt("DELETE FROM delegated WHERE board=? AND gid=?");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)move->board);
    sqlite3_bind_int(s, 2, (int)move->from);
    rc = sqlite3_step(s);
    sqlite3_finalize(s);
    return rc == SQLITE_DONE;
}

static int mark_done(uint32_t board) {
    sqlite3_stmt *s = feature_stmt("UPDATE group_moves SET done=1 WHERE board=?");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)board);
    int rc = sqlite3_step(s);
    sqlite3_finalize(s);
    return rc == SQLITE_DONE;
}

/** Only the delegation and the completion marker roll back together.
 * Replaying either journal after a partial failure is idempotent. */
static int apply_move(const GroupMove *move) {
    if (catalog_replace_group(move->board, move->actor, move->from, move->to) <= 0 ||
        members_group_move(move->actor, move->from, move->to) <= 0) {
        return 0;
    }
    if (!feature_exec("BEGIN IMMEDIATE")) {
        return 0;
    }
    if (!move_delegation(move) || !mark_done(move->board) || !feature_exec("COMMIT")) {
        feature_exec("ROLLBACK");
        return 0;
    }
    return 1;
}

int catalog_group_repository_recover(void) {
    if (!catalog_group_repository_ready()) {
        return 0;
    }
    for (;;) {
        GroupMove move;
        int rc = next_move(&move);
        if (rc == SQLITE_DONE) {
            return 1;
        }
        if (rc != SQLITE_ROW || !apply_move(&move)) {
            return 0;
        }
    }
}

int catalog_group_repository_delegate(uint32_t actor, uint32_t board, unsigned group) {
    (void)actor;
    if (!catalog_group_repository_ready()) {
        return 0;
    }
    sqlite3_stmt *s = feature_stmt(group ? "INSERT OR IGNORE INTO delegated VALUES(?,?)"
                                         : "DELETE FROM delegated WHERE board=?");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)board);
    if (group) {
        sqlite3_bind_int(s, 2, (int)group);
    }
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}

int catalog_group_repository_move(uint32_t actor, uint32_t board, unsigned from, unsigned to) {
    if (!catalog_group_repository_ready()) {
        return 0;
    }
    sqlite3_stmt *s = feature_stmt(
        "INSERT INTO group_moves VALUES(?,?,?,?,0) ON CONFLICT(board) DO UPDATE SET "
        "actor=excluded.actor,source=excluded.source,destination=excluded.destination,done=0");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)board);
    sqlite3_bind_int(s, 2, (int)actor);
    sqlite3_bind_int(s, 3, (int)from);
    sqlite3_bind_int(s, 4, (int)to);
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    if (!ok) {
        return 0;
    }
    if (!catalog_group_repository_recover()) {
        feature_fail();
        return 0;
    }
    return 1;
}
