/* Link the production repository against an in-memory SQLite connection.
 * ACL/member journals are stubbed to isolate intent/transaction/replay order. */
#include "catalog_group_repository.h"
#include "catalog.h"
#include "members.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>
#include "board_feature_fixture.inc"

static int acl_failure, member_failure, acl_done, member_done;
static unsigned acl_calls, member_calls, acl_changes, member_changes;
static int multiple_moves;
static uint32_t pending_actor;

static void sql(const char *text) {
    assert(sqlite3_exec(features_db, text, NULL, NULL, NULL) == SQLITE_OK);
}
static int scalar(const char *text) {
    sqlite3_stmt *s = NULL;
    assert(sqlite3_prepare_v2(features_db, text, -1, &s, NULL) == SQLITE_OK);
    assert(sqlite3_step(s) == SQLITE_ROW);
    int n = sqlite3_column_int(s, 0);
    assert(sqlite3_finalize(s) == SQLITE_OK);
    return n;
}
int catalog_replace_group(uint32_t board, uint32_t actor, unsigned from, unsigned to) {
    if (multiple_moves) {
        check_idle_reader();
        assert(!pending_actor && board >= 2 && board <= 4 && actor == board);
        assert(from == 2 * board + 6 && to == from + 1);
        pending_actor = actor;
        acl_calls++;
        return 1;
    }
    assert(board == 2 && actor == 1 && from == 10 && to == 11);
    acl_calls++;
    assert(
        scalar(
            "SELECT count(*) FROM group_moves WHERE board=2 AND actor=1 AND source=10 AND destination=11 AND done=0") ==
        1);
    if (acl_failure) {
        return 0;
    }
    if (acl_done) {
        return 2;
    }
    acl_done = 1;
    acl_changes++;
    return 1;
}
int members_group_move(uint32_t actor, unsigned from, unsigned to) {
    if (multiple_moves) {
        check_idle_reader();
        assert(pending_actor && actor == pending_actor);
        assert(from == 2 * actor + 6 && to == from + 1);
        pending_actor = 0;
        member_calls++;
        return 1;
    }
    assert(actor == 1 && from == 10 && to == 11 && acl_done);
    member_calls++;
    if (member_failure) {
        return -1;
    }
    if (!member_done) {
        member_changes++;
        member_done = 1;
    }
    return 1;
}
static void reset(void) {
    if (features_db) {
        assert(sqlite3_close(features_db) == SQLITE_OK);
    }
    assert(sqlite3_open(":memory:", &features_db) == SQLITE_OK);
    features_broken = 0;
    sql("CREATE TABLE delegated(board INTEGER,gid INTEGER,PRIMARY KEY(board,gid));CREATE TABLE group_moves(board INTEGER PRIMARY KEY,actor INTEGER,source INTEGER,destination INTEGER,done INTEGER);");
    acl_failure = member_failure = acl_done = member_done = 0;
    acl_calls = member_calls = acl_changes = member_changes = 0;
}
static void source(void) {
    sql("INSERT INTO delegated VALUES(2,10),(2,12),(3,10)");
}
static void complete(void) {
    assert(scalar("SELECT done FROM group_moves WHERE board=2") == 1);
    assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=10") == 0);
    assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=11") == 1);
    assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=12") == 1);
    assert(scalar("SELECT count(*) FROM delegated WHERE board=3 AND gid=10") == 1);
    assert(sqlite3_get_autocommit(features_db));
}
/* Allow the intent to commit. Only the final SQLite transaction fails. */
static int reject_completion(void *unused) {
    (void)unused;
    return member_done;
}

static void interrupted_delegation(void) {
    static const char *const failures[] = {
        "CREATE TRIGGER interrupt_move BEFORE INSERT ON delegated BEGIN "
        "SELECT RAISE(ABORT,'test insert');END;",
        "CREATE TRIGGER interrupt_move BEFORE DELETE ON delegated BEGIN "
        "SELECT RAISE(ABORT,'test delete');END;",
        NULL,
    };
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); i++) {
        reset();
        source();
        if (failures[i]) {
            sql(failures[i]);
        } else {
            sqlite3_commit_hook(features_db, reject_completion, NULL);
        }
        assert(!catalog_group_repository_move(1, 2, 10, 11));
        assert(features_broken && acl_done && member_done);
        assert(sqlite3_get_autocommit(features_db) && !sqlite3_next_stmt(features_db, NULL));
        assert(scalar("SELECT done FROM group_moves WHERE board=2") == 0);
        assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=10") == 1);
        assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=11") == 0);
        assert(!catalog_group_repository_move(1, 2, 12, 13));
        assert(!catalog_group_repository_recover());
        assert(acl_calls == 1 && member_calls == 1);

        sqlite3_commit_hook(features_db, NULL, NULL);
        sql("DROP TRIGGER IF EXISTS interrupt_move");
        features_broken = 0;
        assert(catalog_group_repository_recover());
        complete();
        assert(catalog_group_repository_recover());
        assert(acl_calls == 2 && member_calls == 2 && acl_changes == 1 && member_changes == 1);
        assert(!sqlite3_next_stmt(features_db, NULL));
    }
    puts(
        "PASS: group delegation insert, delete and commit failures preserve the intent for replay");
}

static void recover_multiple_moves(void) {
    reset();
    multiple_moves = 1;
    sql("INSERT INTO group_moves VALUES(2,2,10,11,0),(3,3,12,13,0),(4,4,14,15,0);"
        "INSERT INTO delegated VALUES(2,10),(3,12),(4,14);"
        "CREATE TRIGGER reject_second BEFORE UPDATE OF done ON group_moves "
        "WHEN (SELECT count(*) FROM group_moves WHERE done=1)=1 "
        "BEGIN SELECT RAISE(ABORT,'second completion'); END;");
    assert(!catalog_group_repository_recover());
    assert(!features_broken && acl_calls == 2 && member_calls == 2);
    assert(sqlite3_get_autocommit(features_db) && !sqlite3_next_stmt(features_db, NULL));
    assert(scalar("SELECT count(*) FROM group_moves WHERE done=1") == 1);
    assert(scalar("SELECT count(*) FROM delegated JOIN group_moves USING(board) "
                  "WHERE gid=CASE WHEN done THEN destination ELSE source END") == 3);

    sql("DROP TRIGGER reject_second");
    assert(catalog_group_repository_recover());
    assert(catalog_group_repository_recover());
    assert(acl_calls == 4 && member_calls == 4 && !pending_actor);
    assert(scalar("SELECT count(*) FROM group_moves WHERE done=0") == 0);
    assert(scalar("SELECT count(*) FROM delegated") == 3);
    assert(scalar("SELECT count(*) FROM delegated JOIN group_moves USING(board) "
                  "WHERE gid=destination") == 3);
    assert(sqlite3_get_autocommit(features_db) && !sqlite3_next_stmt(features_db, NULL));
    multiple_moves = 0;
    puts("PASS: group recovery resumes pending moves after a later completion fails");
}

static void check_delegation(void) {
    reset();
    assert(catalog_group_repository_delegate(1, 2, 10));
    assert(catalog_group_repository_delegate(1, 2, 10));
    assert(catalog_group_repository_delegate(1, 2, 11));
    assert(catalog_group_repository_delegate(1, 3, 10));
    assert(scalar("SELECT count(*) FROM delegated") == 3);
    assert(catalog_group_repository_delegate(1, 2, 0));
    assert(catalog_group_repository_delegate(1, 2, 0));
    assert(scalar("SELECT count(*) FROM delegated") == 1);
    assert(scalar("SELECT board FROM delegated") == 3);
    puts("PASS: existing delegation schema, duplicate add, clear and board isolation");
}

static void recover_move_intent(void) {
    reset();
    source();
    assert(catalog_group_repository_move(1, 2, 10, 11));
    complete();
    assert(acl_changes == 1 && member_changes == 1);
    assert(catalog_group_repository_recover());
    assert(catalog_group_repository_recover());
    assert(acl_calls == 1 && member_calls == 1);
    puts("PASS: intent before external journals; done plans skipped on repeated recovery");

    reset();
    source();
    sql("INSERT INTO delegated VALUES(2,11)");
    assert(catalog_group_repository_move(1, 2, 10, 11));
    complete();
    assert(scalar("SELECT count(*) FROM delegated") == 3);
    reset();
    source();
    sql("INSERT INTO group_moves VALUES(2,1,10,11,0)");
    assert(catalog_group_repository_recover());
    complete();
    puts("PASS: existing destination coalesces and startup recovers an untouched intent");
}

static void recover_acl_failure(void) {
    reset();
    source();
    acl_failure = 1;
    assert(!catalog_group_repository_move(1, 2, 10, 11) && features_broken);
    assert(scalar("SELECT done FROM group_moves WHERE board=2") == 0 && !member_calls);
    assert(!catalog_group_repository_delegate(1, 2, 12));
    assert(!catalog_group_repository_recover());
    features_broken = 0;
    acl_failure = 0;
    assert(catalog_group_repository_recover());
    complete();
    puts("PASS: ACL failure leaves intent pending and broken store refuses subsequent writes");
}

static void recover_member_failure(void) {
    reset();
    source();
    member_failure = 1;
    assert(!catalog_group_repository_move(1, 2, 10, 11) && features_broken && acl_done &&
           !member_done);
    assert(scalar("SELECT done FROM group_moves WHERE board=2") == 0);
    features_broken = 0;
    member_failure = 0;
    assert(catalog_group_repository_recover());
    complete();
    assert(acl_changes == 1 && member_changes == 1 && acl_calls == 2);
    puts(
        "PASS: restart after ACL-only progress reapplies idempotent work without losing the intent");
}

static void recover_completion_failure(void) {
    reset();
    source();
    sql("CREATE TRIGGER fail_done BEFORE UPDATE OF done ON group_moves BEGIN SELECT RAISE(ABORT,'test-only');END;");
    assert(!catalog_group_repository_move(1, 2, 10, 11) && features_broken);
    assert(acl_done && member_done && sqlite3_get_autocommit(features_db));
    assert(scalar("SELECT done FROM group_moves WHERE board=2") == 0);
    assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=10") == 1);
    assert(scalar("SELECT count(*) FROM delegated WHERE board=2 AND gid=11") == 0);
    sql("DROP TRIGGER fail_done");
    features_broken = 0;
    assert(catalog_group_repository_recover());
    complete();
    assert(acl_changes == 1 && member_changes == 1);
    puts(
        "PASS: completion failure rolls back delegation plus done marker, retaining external progress");
}

static void refuse_unwritable_storage(void) {
    reset();
    source();
    sql("PRAGMA query_only=ON");
    assert(!catalog_group_repository_delegate(1, 2, 11));
    assert(!catalog_group_repository_move(1, 2, 10, 11));
    assert(!acl_calls && !member_calls && scalar("SELECT count(*) FROM group_moves") == 0);
    assert(scalar("SELECT count(*) FROM delegated") == 3);
    sql("PRAGMA query_only=OFF");
    sql("DROP TABLE delegated");
    assert(!catalog_group_repository_delegate(1, 2, 10));
    puts("PASS: read-only/schema failure does not publish an intent or call external writers");
}

int main(void) {
    assert(!catalog_group_repository_ready());
    check_delegation();

    recover_move_intent();

    recover_acl_failure();

    recover_member_failure();

    recover_completion_failure();

    interrupted_delegation();
    recover_multiple_moves();

    refuse_unwritable_storage();

    assert(sqlite3_close(features_db) == SQLITE_OK);
    features_db = NULL;
    assert(!catalog_group_repository_ready());
    assert(!catalog_group_repository_delegate(1, 2, 10));
    assert(!catalog_group_repository_move(1, 2, 10, 11));
    assert(!catalog_group_repository_recover());
    puts("PASS: closed storage fails safely; all statements finalized");
    return 0;
}
