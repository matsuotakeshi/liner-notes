#ifndef LINER_BOARD_FEATURE_STORE_H
#define LINER_BOARD_FEATURE_STORE_H

/** @file
 * @brief Private SQL access for repositories on the single board worker.
 * The settings database remains owned by board startup and shutdown.
 */
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>

/** Open settings for the borrowed board base path, import legacy settings once,
 * then recover group moves before board deletions. Return 1 on success.
 * Failure is fatal to startup. Do not admit jobs or retry in this process. */
int board_feature_store_open(const char *base);

/** Close the settings connection after workers stop. Does not clear a failure. */
void board_feature_store_close(void);

/** Return 1 only while the settings connection is open and healthy. */
int feature_ready(void);

/** Mark the open settings store unhealthy after an uncertain durable update
 * or failed lookup. The worker must not accept further dependent requests. */
void feature_fail(void);

/** Execute trusted, static SQL on the open settings database. Return 1 on success. */
int feature_exec(const char *sql);

/** Prepare trusted SQL on the same connection. Bind all input values separately.
 * Return NULL on failure. The caller must finalize each returned statement. */
sqlite3_stmt *feature_stmt(const char *sql);

/** Execute a fixed write with signed int bindings on the worker connection.
 * Start each slot at NULL, reuse it for one trusted SQL string only, and
 * finalize it even on failure. Borrow values for this call and bind every
 * parameter again. Return 1 on completion, 0 to stop the pass on error. */
static inline int feature_write_ints(sqlite3_stmt **slot, const char *sql, const int *values,
                                     int count) {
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

/** Prepare a member preference query only on a healthy connection.
 * Recovery code may still need feature_stmt() while the store is unhealthy. */
static inline sqlite3_stmt *feature_ready_stmt(const char *sql) {
    return feature_ready() ? feature_stmt(sql) : NULL;
}

/** Bind the first numeric key on the worker connection without narrowing it.
 * Like feature_stmt(), this does not check store health. The repository
 * validates the key and finalizes the returned statement. Return NULL on
 * preparation or binding failure. */
static inline sqlite3_stmt *feature_key_stmt(const char *sql, uint32_t key) {
    sqlite3_stmt *s = feature_stmt(sql);
    if (s && sqlite3_bind_int64(s, 1, key) != SQLITE_OK) {
        sqlite3_finalize(s);
        return NULL;
    }
    return s;
}

/** As feature_key_stmt(), but refuse to prepare on an unhealthy connection. */
static inline sqlite3_stmt *feature_ready_key_stmt(const char *sql, uint32_t key) {
    return feature_ready() ? feature_key_stmt(sql, key) : NULL;
}

/** Prepare a series of member checkpoint lookups for one user and kind.
 * Return NULL on failure. The caller must finalize the reader on all paths
 * before publishing results or ending the worker operation. */
sqlite3_stmt *feature_scoped_reader(uint32_t user, unsigned kind);

/** Read one nonempty, borrowed scope on a feature_scoped_reader handle.
 * Return 1 with a nonnegative stamp (zero when absent). On failure return
 * 0, discard the output and finalize the reader. Never retain a row cursor. */
int feature_read_scope(sqlite3_stmt *reader, const char *scope, uint64_t *stamp);

#endif
