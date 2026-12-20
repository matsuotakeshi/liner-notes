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

static int save_target(uint32_t actor, const BoardDeletion *target) {
    sqlite3_stmt *s =
        feature_stmt("INSERT INTO board_deletions VALUES(?,?,?,0) ON CONFLICT(board) DO UPDATE SET "
                     "actor=excluded.actor,depth=excluded.depth,done=0");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)target->board);
    sqlite3_bind_int(s, 2, (int)actor);
    sqlite3_bind_int(s, 3, (int)target->depth);
    int ok = sqlite3_step(s) == SQLITE_DONE;
    sqlite3_finalize(s);
    return ok;
}

/** Only failures inside this transaction can roll back the plan. */
static int save_plan(uint32_t actor, const BoardDeletion *plan, size_t count) {
    if (!feature_exec("BEGIN IMMEDIATE")) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        if (!save_target(actor, &plan[i])) {
            feature_exec("ROLLBACK");
            return 0;
        }
    }
    if (!feature_exec("COMMIT")) {
        feature_exec("ROLLBACK");
        return 0;
    }
    return 1;
}

/** Copy the next board and actor before closing the reader. SQLITE_DONE
 * means the entire plan has completed. Other non-row results stop recovery. */
static int next_target(uint32_t *board, uint32_t *actor) {
    sqlite3_stmt *s = feature_stmt(
        "SELECT board,actor FROM board_deletions WHERE done=0 ORDER BY depth DESC,board LIMIT 1");
    if (!s) {
        return SQLITE_ERROR;
    }
    int rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        *board = (uint32_t)sqlite3_column_int(s, 0);
        *actor = (uint32_t)sqlite3_column_int(s, 1);
    }
    sqlite3_finalize(s);
    return rc;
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

static int mark_complete(uint32_t board) {
    sqlite3_stmt *s = feature_stmt("UPDATE board_deletions SET done=1 WHERE board=?");
    if (!s) {
        return 0;
    }
    sqlite3_bind_int(s, 1, (int)board);
    int rc = sqlite3_step(s);
    sqlite3_finalize(s);
    return rc == SQLITE_DONE;
}

int board_topology_repository_recover(void) {
    uint32_t board;
    uint32_t actor;
    int rc;
    while ((rc = next_target(&board, &actor)) == SQLITE_ROW) {
        if (!apply_target(board, actor) || !mark_complete(board)) {
            return 0;
        }
    }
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
