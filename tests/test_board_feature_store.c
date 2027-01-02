/* Exercise real sidecars in the test runner's empty temporary directory. */
#define _POSIX_C_SOURCE 200809L
#include "board_feature_store.h"
#include "board_topology_repository.h"
#include "catalog_group_repository.h"
#include "board_store.h"
#include "board_conference.h"
#include "board_dispatch.h"
#include "link_repository.h"
#include "storage_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

static const char *database;
static int recovery_step;
static int refuse_step;
static int expected_guests;
static sqlite3 *schema_connection;

void board_conference_execute(sqlite3 *db, const BoardRequest *q, BoardResult *r) {
    assert(db == schema_connection);
    assert(!q && !r);
}

const char *storage_database(void) {
    return database;
}

static int scalar(const char *sql) {
    sqlite3_stmt *query = feature_stmt(sql);
    assert(query);
    assert(sqlite3_step(query) == SQLITE_ROW);
    int value = sqlite3_column_int(query, 0);
    assert(sqlite3_finalize(query) == SQLITE_OK);
    return value;
}

int conference_schema(sqlite3 *db) {
    assert(db && recovery_step == 0);
    schema_connection = db;
    assert(scalar("PRAGMA synchronous") == 2);
    assert(scalar("PRAGMA busy_timeout") == 5000);
    recovery_step = 1;
    return refuse_step != 1;
}

int catalog_group_repository_recover(void) {
    assert(recovery_step == 1);
    assert(scalar("SELECT count(*) FROM guest_boards") == expected_guests);
    if (database) {
        assert(scalar("SELECT count(*) FROM storage_imports WHERE name='features'") == 1);
    }
    recovery_step = 2;
    return refuse_step != 2;
}

int board_topology_repository_recover(void) {
    assert(recovery_step == 2 && board_topology_repository_ready());
    recovery_step = 3;
    return refuse_step != 3;
}

static void close_settings(void) {
    board_feature_store_close();
    schema_connection = NULL;
    board_dispatch_conference(NULL, NULL);
    assert(!feature_ready());
    recovery_step = 0;
}

static void seed(const char *name, const char *sql) {
    sqlite3 *db = NULL;
    assert(sqlite3_open(name, &db) == SQLITE_OK);
    assert(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void check_journal(const char *mode) {
    sqlite3_stmt *query = feature_stmt("PRAGMA journal_mode");
    assert(query && sqlite3_step(query) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(query, 0), mode));
    assert(sqlite3_finalize(query) == SQLITE_OK);
}

static void check_sidecar(void) {
    assert(!feature_ready());
    assert(board_feature_store_open("local"));
    board_dispatch_conference(NULL, NULL);
    check_journal("delete");
    assert(scalar("SELECT count(*) FROM sqlite_master WHERE name='storage_imports'") == 0);
#ifndef _WIN32
    struct stat info;
    assert(stat("local.features.sqlite", &info) == 0);
    assert((info.st_mode & 0777) == 0600);
#endif
    assert(recovery_step == 3);
    close_settings();
}

#ifndef _WIN32
static void check_link_rejection(void) {
    database = "reject.sqlite";
    assert(symlink("local.features.sqlite", "symbolic.features.sqlite") == 0);
    assert(!board_feature_store_open("symbolic"));
    assert(!feature_ready() && recovery_step == 0);
    assert(link("local.features.sqlite", "hard.features.sqlite") == 0);
    assert(!board_feature_store_open("hard"));
    assert(recovery_step == 1);
    assert(scalar("SELECT count(*) FROM storage_imports") == 0);
    close_settings();
    /* An existing file in a parent component is ENOTDIR, not a missing sidecar. */
    assert(!board_feature_store_open("local.features.sqlite/invalid"));
    assert(recovery_step == 1);
    assert(scalar("SELECT count(*) FROM storage_imports") == 0);
    close_settings();
    puts("PASS: settings import rejects symbolic and multiple hard links");
}
#endif

static void check_import(void) {
    database = "shared.sqlite";
    seed(database, "CREATE TABLE guest_boards(id INTEGER PRIMARY KEY,value INTEGER);"
                   "INSERT INTO guest_boards VALUES(1,9)");
    seed("old.features.sqlite", "CREATE TABLE guest_boards(id,value);"
                                "INSERT INTO guest_boards VALUES(1,0),(2,1);"
                                "CREATE TABLE delegated(board);");
    /* A late table with incompatible columns must roll back the earlier copy. */
    assert(!board_feature_store_open("old"));
    assert(recovery_step == 1);
    assert(scalar("SELECT count(*) FROM guest_boards") == 1);
    assert(scalar("SELECT count(*) FROM storage_imports") == 0);
    close_settings();

    seed("old.features.sqlite", "DROP TABLE delegated;"
                                "CREATE TABLE net_cock_subscriptions(user,board);"
                                "INSERT INTO net_cock_subscriptions VALUES(7,8)");
    expected_guests = 2;
    assert(board_feature_store_open("old"));
    check_journal("wal");
    assert(scalar("SELECT value FROM guest_boards WHERE id=1") == 9);
    assert(scalar("SELECT value FROM guest_boards WHERE id=2") == 1);
    assert(scalar("SELECT board FROM net_cock_subscriptions WHERE user=7") == 8);
    close_settings();

    seed("old.features.sqlite", "INSERT INTO guest_boards VALUES(3,1)");
    assert(board_feature_store_open("old"));
    assert(recovery_step == 3);
    close_settings();
}

/* A late marker error must leave neither imported rows nor a pending transaction.
 * Retry from a fresh connection after repairing the destination. */
static void check_marker_failure(void) {
    database = "marker.sqlite";
    seed(database, "CREATE TABLE storage_imports(name TEXT PRIMARY KEY);"
                   "CREATE TRIGGER stop_import BEFORE INSERT ON storage_imports "
                   "BEGIN SELECT RAISE(ABORT,'marker unavailable'); END");
    seed("marker.features.sqlite", "CREATE TABLE guest_boards(id,value);"
                                   "INSERT INTO guest_boards VALUES(7,1)");
    assert(!board_feature_store_open("marker") && recovery_step == 1);
    assert(sqlite3_get_autocommit(schema_connection));
    assert(!sqlite3_db_filename(schema_connection, "legacy"));
    assert(scalar("SELECT count(*) FROM guest_boards") == 0);
    assert(scalar("SELECT count(*) FROM storage_imports") == 0);
    close_settings();

    seed(database, "DROP TRIGGER stop_import");
    expected_guests = 1;
    assert(board_feature_store_open("marker") && recovery_step == 3);
    assert(scalar("SELECT value FROM guest_boards WHERE id=7") == 1);
    close_settings();
    expected_guests = 0;
}

static void check_recovery(void) {
    database = "empty.sqlite";
    expected_guests = 0;
    for (refuse_step = 1; refuse_step <= 3; refuse_step++) {
        assert(!board_feature_store_open("missing"));
        assert(recovery_step == refuse_step);
        close_settings();
    }
    refuse_step = 0;
    seed("missing.features.sqlite", "CREATE TABLE guest_boards(id,value);"
                                    "INSERT INTO guest_boards VALUES(4,1)");
    assert(board_feature_store_open("missing"));
    assert(recovery_step == 3);
    assert(board_settings_healthy());
    link_repository_fail();
    assert(!board_settings_healthy());
    assert(!feature_ready() && !board_topology_repository_ready());
    close_settings();
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--temporary-directory")) {
        return 1;
    }
    assert(board_settings_healthy());
    check_sidecar();
    assert(board_settings_healthy());
    puts("PASS: settings sidecar uses DELETE journaling without a shared import marker");
#ifndef _WIN32
    check_link_rejection();
#endif
    check_import();
    puts("PASS: settings import rolls back partial copies, retains conflicts and runs once");
    check_marker_failure();
    check_recovery();
    assert(!board_settings_healthy());
    puts("PASS: settings recovery stops at schema, group or topology failure in order");
    return 0;
}
