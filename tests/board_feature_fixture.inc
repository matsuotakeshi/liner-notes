/* Supply only the board worker connection boundary for isolated SQLite tests. */
#include "board_feature_store.h"
#include <assert.h>

static sqlite3 *features_db;
static int features_broken;

int feature_ready(void) {
    return features_db && !features_broken;
}

void feature_fail(void) {
    features_broken = 1;
}

int feature_exec(const char *text) {
    return sqlite3_exec(features_db, text, NULL, NULL, NULL) == SQLITE_OK;
}

sqlite3_stmt *feature_stmt(const char *text) {
    sqlite3_stmt *s = NULL;
    return sqlite3_prepare_v2(features_db, text, -1, &s, NULL) == SQLITE_OK ? s : NULL;
}

static inline void check_idle_reader(void) {
    assert(sqlite3_get_autocommit(features_db));
    sqlite3_stmt *stmt = sqlite3_next_stmt(features_db, NULL);
    while (stmt) {
        assert(!sqlite3_stmt_busy(stmt));
        stmt = sqlite3_next_stmt(features_db, stmt);
    }
}
