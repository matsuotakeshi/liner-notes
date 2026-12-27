/* The serialized worker persists the complete plan before touching article
 * or policy journals. Startup replays the same rows before admitting jobs. */
#include "board_topology_repository.h"
#include "article_repository.h"
#include "board_access.h"
#include "board_feature_store.h"
#include "board_index.h"
#include "board_policy.h"
#include "catalog.h"
#include "extras.h"

/** Finalize the plan writer before committing or rolling back. Only a
 * failure inside this transaction can roll back the plan. */
static int save_plan(uint32_t actor, const BoardDeletion *plan, size_t count) {
    if (!feature_exec("BEGIN IMMEDIATE")) {
        return 0;
    }
    const char *sql =
        "INSERT INTO board_deletions VALUES(?,?,?,0) ON CONFLICT(board) DO UPDATE SET "
        "actor=excluded.actor,depth=excluded.depth,done=0";
    sqlite3_stmt *writer = NULL;
    int ok = 1;
    for (size_t i = 0; i < count; i++) {
        const int values[] = {(int)plan[i].board, (int)actor, (int)plan[i].depth};
        if (!feature_write_ints(&writer, sql, values, 3)) {
            ok = 0;
            break;
        }
    }
    sqlite3_finalize(writer);
    if (!ok || !feature_exec("COMMIT")) {
        feature_exec("ROLLBACK");
        return 0;
    }
    return 1;
}

/** Release the read cursor before changing either journal. The next step
 * must see the latest completion markers and repeat the ordered lookup. */
static int next_target(sqlite3_stmt *s, uint32_t *board, uint32_t *actor) {
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        *board = (uint32_t)sqlite3_column_int(s, 0);
        *actor = (uint32_t)sqlite3_column_int(s, 1);
    }
    return sqlite3_reset(s) == SQLITE_OK ? rc : SQLITE_ERROR;
}

/** A previous attempt may already have withdrawn articles or deleted the
 * board before writing its completion marker. Do not repeat journal entries. */
static int apply_target(uint32_t board, uint32_t actor) {
    if (board == 1 || !catalog_known(board)) {
        return 0;
    }
    uint32_t count = article_repository_count();
    for (uint32_t id = 1; id <= count; id++) {
        if (board_index_board_of(id) == board && !extras_removed(id) &&
            !extras_set('D', id, actor, "")) {
            return 0;
        }
    }
    return policy_deleted(board) || policy_delete(board, actor);
}

int board_topology_repository_recover(void) {
    sqlite3_stmt *reader = feature_stmt(
        "SELECT board,actor FROM board_deletions WHERE done=0 ORDER BY depth DESC,board LIMIT 1");
    if (!reader) {
        return 0;
    }
    const char *sql = "UPDATE board_deletions SET done=1 WHERE board=?";
    sqlite3_stmt *complete = NULL;
    uint32_t board;
    uint32_t actor;
    int rc = next_target(reader, &board, &actor);
    while (rc == SQLITE_ROW) {
        const int key = (int)board;
        if (!apply_target(board, actor) || !feature_write_ints(&complete, sql, &key, 1)) {
            break;
        }
        rc = next_target(reader, &board, &actor);
    }
    sqlite3_finalize(complete);
    sqlite3_finalize(reader);
    return rc == SQLITE_DONE;
}

int board_topology_repository_cascade(uint32_t actor, const BoardDeletion *plan, size_t count) {
    if (!save_plan(actor, plan, count)) {
        return 0;
    }
    if (!board_topology_repository_recover() || !board_access_compact()) {
        feature_fail();
        return 0;
    }
    return 1;
}
