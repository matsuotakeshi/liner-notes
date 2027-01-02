#define _POSIX_C_SOURCE 200809L
#include "board_feature_store.h"
#include "board_conference.h"
#include "board_dispatch.h"
#include "board_store.h"
#include "board_subscriptions.h"
#include "board_topology_repository.h"
#include "catalog_group_repository.h"
#include "link_repository.h"
#include "link_schema.h"
#include "member_settings_repository.h"
#include "mmm_notes_repository.h"
#include "storage_sqlite.h"
#include "ui_profile.h"
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

/* Only startup, the serialized worker and shutdown use this connection.
 * A failed settings update remains sticky even after closing the handle. */
static sqlite3 *features_db;
static int features_broken;

int feature_ready(void) {
    return features_db && !features_broken;
}

void feature_fail(void) {
    features_broken = 1;
}

int feature_exec(const char *sql) {
    return sqlite3_exec(features_db, sql, NULL, NULL, NULL) == SQLITE_OK;
}

sqlite3_stmt *feature_stmt(const char *sql) {
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(features_db, sql, -1, &statement, NULL) != SQLITE_OK) {
        return NULL;
    }
    return statement;
}

int board_settings_healthy(void) {
    return !features_broken;
}

void link_repository_fail(void) {
    feature_fail();
}

void board_dispatch_conference(const BoardRequest *q, BoardResult *r) {
    board_conference_execute(features_db, q, r);
}

int board_topology_repository_ready(void) {
    return feature_ready();
}

/* Only SQLITE_DONE means a lookup found no row. An error must stop the
 * import before an incomplete copy can be marked as complete. */
static int import_step(const char *sql, const char *value) {
    sqlite3_stmt *statement = feature_stmt(sql);
    if (!statement) {
        return SQLITE_ERROR;
    }
    int result = sqlite3_bind_text(statement, 1, value, -1, SQLITE_STATIC);
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
    }
    return sqlite3_finalize(statement) == SQLITE_OK ? result : SQLITE_ERROR;
}

/* Only names from the fixed import list may be interpolated as SQL identifiers.
 * Earlier installations can lack entire tables. Keep the shared row on conflict. */
static int import_table(const char *table) {
    int result =
        import_step("SELECT 1 FROM legacy.sqlite_master WHERE type='table' AND name=?", table);
    if (result != SQLITE_ROW) {
        return result == SQLITE_DONE;
    }
    char command[256];
    snprintf(command, sizeof(command), "INSERT OR IGNORE INTO %s SELECT * FROM legacy.%s", table,
             table);
    return feature_exec(command);
}

static int import_tables(void) {
    static const char *const tables[] = {
        "board_deletions",  "ui_preferences",     "display_languages", "terminal_charsets",
        "menu_preferences", "guest_boards",       "news_scoped",       "news",
        "delegated",        "group_moves",        "applications",      "link_articles",
        "mmm_board_labels", "mmm_scanlist",       "mmm_scan_rules",    "big_model_scanlist",
        "wwiv_scanlist",    "erika_scanlist",     "mmm_signatures",    "conference_rooms",
        "conference_lines", "conference_read",    "topic_lines",       "topic_read",
        "wani_board_views", "wani_subscriptions", "net_cock_mode",     "net_cock_subscriptions"};
    for (size_t i = 0; i < sizeof(tables) / sizeof(*tables); i++) {
        if (!import_table(tables[i])) {
            return 0;
        }
    }
    return 1;
}

/* Even absence is recorded once. Recovery must see a committed import.
 * A failed COMMIT can leave a transaction open. Release it before DETACH. */
static int copy_settings(int legacy) {
    if (!feature_exec("BEGIN IMMEDIATE")) {
        return 0;
    }
    if ((!legacy || import_tables()) &&
        feature_exec("INSERT INTO storage_imports VALUES('features');COMMIT")) {
        return 1;
    }
    if (!sqlite3_get_autocommit(features_db)) {
        feature_exec("ROLLBACK");
    }
    return 0;
}

static int import_settings(const char *path) {
    if (!storage_database()) {
        return 1;
    }
    if (!feature_exec("CREATE TABLE IF NOT EXISTS storage_imports(name TEXT PRIMARY KEY)")) {
        return 0;
    }
    int marker = import_step("SELECT 1 FROM storage_imports WHERE name=?", "features");
    if (marker != SQLITE_DONE) {
        return marker == SQLITE_ROW;
    }
    struct stat st;
    if (lstat(path, &st)) {
        return errno == ENOENT && copy_settings(0);
    }
    if (!S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        import_step("ATTACH DATABASE ? AS legacy", path) != SQLITE_DONE) {
        return 0;
    }
    int copied = copy_settings(1);
    return feature_exec("DETACH DATABASE legacy") && copied;
}

static int create_settings_schema(void) {
    return feature_exec(
               "PRAGMA synchronous=FULL;"
               "CREATE TABLE IF NOT EXISTS board_deletions(board INTEGER PRIMARY KEY,actor "
               "INTEGER,depth INTEGER,done INTEGER);"
               "CREATE TABLE IF NOT EXISTS menu_preferences(id INTEGER PRIMARY KEY,value "
               "INTEGER);"
               "CREATE TABLE IF NOT EXISTS guest_boards(id INTEGER PRIMARY KEY,value "
               "INTEGER);"
               "CREATE TABLE IF NOT EXISTS news_scoped(user INTEGER,kind INTEGER,scope "
               "TEXT,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind,scope));"
               "CREATE TABLE IF NOT EXISTS news(user INTEGER,kind INTEGER,stamp INTEGER NOT "
               "NULL,PRIMARY KEY(user,kind));"
               "CREATE TABLE IF NOT EXISTS delegated(board INTEGER,gid INTEGER,PRIMARY "
               "KEY(board,gid));"
               "CREATE TABLE IF NOT EXISTS group_moves(board INTEGER PRIMARY KEY,actor "
               "INTEGER,source INTEGER,destination INTEGER,done INTEGER);"
               "CREATE TABLE IF NOT EXISTS applications(user INTEGER,field TEXT,value "
               "TEXT,PRIMARY KEY(user,field));") &&
           feature_exec(UI_PREFERENCE_SCHEMA) && feature_exec(MEMBER_LOCALE_SCHEMA) &&
           feature_exec(MEMBER_THEME_SCHEMA) && feature_exec(MEMBER_CHARSET_SCHEMA) &&
           feature_exec(MMM_NOTES_SCHEMA) && feature_exec(WANI_SETTINGS_SCHEMA) &&
           feature_exec(NET_COCK_SCHEMA) && feature_exec(LINK_ARTICLES_SCHEMA) &&
           conference_schema(features_db);
}

int board_feature_store_open(const char *base) {
    char path[4096];
    if (snprintf(path, sizeof(path), "%s.features.sqlite", base) >= (int)sizeof(path)) {
        return 0;
    }
#ifndef _WIN32
    struct stat st;
    if (!lstat(path, &st) && !S_ISREG(st.st_mode)) {
        return 0;
    }
#endif
    if (sqlite3_open_v2(storage_database() ? storage_database() : path, &features_db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        return 0;
    }
#ifndef _WIN32
    if (!storage_database() && chmod(path, 0600)) {
        return 0;
    }
#endif
    sqlite3_busy_timeout(features_db, 5000);
    return feature_exec(storage_database() ? "PRAGMA journal_mode=WAL"
                                           : "PRAGMA journal_mode=DELETE") &&
           create_settings_schema() && import_settings(path) &&
           catalog_group_repository_recover() && board_topology_repository_recover();
}

void board_feature_store_close(void) {
    sqlite3_close(features_db);
    features_db = NULL;
}
