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

/* A recovery pass owns these statements. Prepare each write only when the
 * corresponding step is reached inside its transaction. */
typedef struct {
    sqlite3_stmt *add;
    sqlite3_stmt *remove;
    sqlite3_stmt *complete;
} GroupWrites;

/** Rebind every numeric field. The caller owns the statement and must
 * finalize it on success or failure. Each slot belongs to one fixed SQL string. */
static int write_group(sqlite3_stmt **slot, const char *sql, const int *values, int count) {
    if (!*slot) {
        *slot = feature_stmt(sql);
    }
    sqlite3_stmt *s = *slot;
    if (!s || sqlite3_bind_parameter_count(s) != count) {
        return 0;
    }
    for (int i = 0; i < count; i++) {
        if (sqlite3_bind_int(s, i + 1, values[i]) != SQLITE_OK) {
            return 0;
        }
    }
    int rc = sqlite3_step(s);
    return sqlite3_reset(s) == SQLITE_OK && rc == SQLITE_DONE;
}

/** Release the read cursor before either journal is updated. */
static int next_move(sqlite3_stmt *s, GroupMove *move) {
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        move->board = (uint32_t)sqlite3_column_int(s, 0);
        move->actor = (uint32_t)sqlite3_column_int(s, 1);
        move->from = (unsigned)sqlite3_column_int(s, 2);
        move->to = (unsigned)sqlite3_column_int(s, 3);
    }
    return sqlite3_reset(s) == SQLITE_OK ? rc : SQLITE_ERROR;
}

/** Only the delegation and the completion marker roll back together.
 * Replaying either journal after a partial failure is idempotent. */
static int apply_move(GroupWrites *writes, const GroupMove *move) {
    if (catalog_replace_group(move->board, move->actor, move->from, move->to) <= 0 ||
        members_group_move(move->actor, move->from, move->to) <= 0) {
        return 0;
    }
    if (!feature_exec("BEGIN IMMEDIATE")) {
        return 0;
    }
    const char *add =
        "INSERT OR IGNORE INTO delegated SELECT board,? FROM delegated WHERE board=? AND gid=?";
    const char *remove = "DELETE FROM delegated WHERE board=? AND gid=?";
    const char *complete = "UPDATE group_moves SET done=1 WHERE board=?";
    const int destination[] = {(int)move->to, (int)move->board, (int)move->from};
    const int source[] = {(int)move->board, (int)move->from};
    const int board = (int)move->board;
    if (!write_group(&writes->add, add, destination, 3) ||
        !write_group(&writes->remove, remove, source, 2) ||
        !write_group(&writes->complete, complete, &board, 1) || !feature_exec("COMMIT")) {
        feature_exec("ROLLBACK");
        return 0;
    }
    return 1;
}

int catalog_group_repository_recover(void) {
    if (!catalog_group_repository_ready()) {
        return 0;
    }
    sqlite3_stmt *reader =
        feature_stmt("SELECT board,actor,source,destination FROM group_moves WHERE done=0 LIMIT 1");
    if (!reader) {
        return 0;
    }
    GroupWrites writes = {0};
    GroupMove move;
    int rc = next_move(reader, &move);
    while (rc == SQLITE_ROW) {
        if (!apply_move(&writes, &move)) {
            break;
        }
        rc = next_move(reader, &move);
    }
    sqlite3_finalize(writes.complete);
    sqlite3_finalize(writes.remove);
    sqlite3_finalize(writes.add);
    sqlite3_finalize(reader);
    return rc == SQLITE_DONE;
}

int catalog_group_repository_delegate(uint32_t actor, uint32_t board, unsigned group) {
    (void)actor;
    if (!catalog_group_repository_ready()) {
        return 0;
    }
    const char *sql = group ? "INSERT OR IGNORE INTO delegated VALUES(?,?)"
                            : "DELETE FROM delegated WHERE board=?";
    const int values[] = {(int)board, (int)group};
    sqlite3_stmt *s = NULL;
    int ok = write_group(&s, sql, values, group ? 2 : 1);
    sqlite3_finalize(s);
    return ok;
}

int catalog_group_repository_move(uint32_t actor, uint32_t board, unsigned from, unsigned to) {
    if (!catalog_group_repository_ready()) {
        return 0;
    }
    const char *sql =
        "INSERT INTO group_moves VALUES(?,?,?,?,0) ON CONFLICT(board) DO UPDATE SET "
        "actor=excluded.actor,source=excluded.source,destination=excluded.destination,done=0";
    const int values[] = {(int)board, (int)actor, (int)from, (int)to};
    sqlite3_stmt *s = NULL;
    int ok = write_group(&s, sql, values, 4);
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
