/* Exercise the repository with real SQL and observable article and policy journals. */
#include "article_repository.h"
#include "board_access.h"
#include "board_index.h"
#include "board_policy.h"
#include "board_topology_repository.h"
#include "catalog.h"
#include "extras.h"
#include <assert.h>
#include <stdio.h>
#include "board_feature_fixture.inc"

static const BoardDeletion plan[] = {{2, 1}, {4, 2}, {3, 2}, {5, 3}};
static const uint32_t expected[] = {5, 3, 4, 2};
static int withdrawn[6];
static int deleted[6];
static size_t changes;
static int compactions;

int catalog_known(uint32_t id) {
    check_idle_reader();
    return id >= 2 && id <= 5;
}

uint32_t article_repository_count(void) {
    return 5;
}

uint32_t board_index_board_of(uint32_t id) {
    return id;
}

int extras_removed(uint32_t id) {
    return withdrawn[id];
}

int extras_set(char kind, uint32_t id, uint32_t actor, const char *text) {
    check_idle_reader();
    assert(kind == 'D' && actor == 17 && !*text);
    assert(!withdrawn[id] && !deleted[id]);
    withdrawn[id] = 1;
    return 1;
}

int policy_deleted(uint32_t board) {
    return deleted[board];
}

int policy_delete(uint32_t board, uint32_t actor) {
    check_idle_reader();
    assert(actor == 17 && withdrawn[board] && !deleted[board]);
    assert(changes < 4 && expected[changes] == board);
    changes++;
    deleted[board] = 1;
    return 1;
}

int board_access_compact(void) {
    check_idle_reader();
    compactions++;
    return 1;
}

static void check_plan(int total, int pending) {
    assert(sqlite3_get_autocommit(features_db));
    assert(!sqlite3_next_stmt(features_db, NULL));
    sqlite3_stmt *s = feature_stmt("SELECT count(*),sum(done=0) FROM board_deletions");
    assert(s && sqlite3_step(s) == SQLITE_ROW);
    assert(sqlite3_column_int(s, 0) == total && sqlite3_column_int(s, 1) == pending);
    assert(sqlite3_finalize(s) == SQLITE_OK);
}

int main(void) {
    assert(sqlite3_open(":memory:", &features_db) == SQLITE_OK);
    assert(feature_exec("CREATE TABLE board_deletions(board INTEGER PRIMARY KEY,actor INTEGER,"
                        "depth INTEGER,done INTEGER)"));
    assert(feature_exec("CREATE TRIGGER block_plan BEFORE INSERT ON board_deletions "
                        "WHEN new.board=3 BEGIN SELECT raise(ABORT,'plan'); END"));
    assert(!board_topology_repository_cascade(17, plan, 4));
    check_plan(0, 0);
    assert(feature_ready() && !changes && !compactions);
    assert(feature_exec("DROP TRIGGER block_plan"));
    puts("PASS: incomplete deletion plan rolls back before journal changes");

    assert(feature_exec("CREATE TRIGGER block_done BEFORE UPDATE ON board_deletions "
                        "WHEN new.board=4 BEGIN SELECT raise(ABORT,'done'); END"));
    assert(!board_topology_repository_cascade(17, plan, 4));
    check_plan(4, 2);
    assert(!feature_ready() && changes == 3 && !compactions);
    puts("PASS: deletion progress stops at a failed completion after journal writes");

    features_broken = 0; /* Simulate reopening the store at startup. */
    assert(feature_exec("DROP TRIGGER block_done"));
    assert(board_topology_repository_recover());
    check_plan(4, 0);
    assert(changes == 4 && !compactions);
    assert(board_topology_repository_recover());
    check_plan(4, 0);
    assert(changes == 4 && !compactions);
    puts("PASS: deletion recovery preserves depth and board order without repeating journals");

    assert(board_topology_repository_cascade(17, plan, 4));
    check_plan(4, 0);
    assert(changes == 4 && compactions == 1);
    assert(sqlite3_close(features_db) == SQLITE_OK);
    puts("PASS: a committed cascade compacts once after all targets complete");
    return 0;
}
