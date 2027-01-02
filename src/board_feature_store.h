#ifndef LINER_BOARD_FEATURE_STORE_H
#define LINER_BOARD_FEATURE_STORE_H

/** @file
 * @brief Private SQL access for repositories on the single board worker.
 * The settings database remains owned by board startup and shutdown.
 */
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>

/** @brief Open settings, import once, then recover groups before board deletions.
 * @param[in] base Borrowed board path used to locate the settings sidecar.
 * @return One on success. On failure stop startup and close the store even if
 * a connection was acquired. Recovery failure does not undo a committed import.
 */
int board_feature_store_open(const char *base);

/** @brief Close after workers stop and all owned statements are finalized.
 * @note Closing does not clear a sticky failure.
 */
void board_feature_store_close(void);

/** @brief Check whether repositories may use the worker connection.
 * @return One only when open and healthy.
 */
int feature_ready(void);

/** @brief Record a sticky failure after an uncertain write or failed lookup.
 * @note The worker must stop accepting dependent requests.
 */
void feature_fail(void);

/** @brief Execute fixed SQL on the open connection, including rollback during cleanup.
 * @param[in] sql Trusted, borrowed SQL with no untrusted fragments.
 * @return One on SQLite success, zero otherwise. Does not check store health.
 */
int feature_exec(const char *sql);

/** @brief Prepare SQL on the worker connection, including for recovery.
 * @param[in] sql Trusted, borrowed SQL. Bind all input values separately.
 * @return Owned statement or NULL on failure. Finalize before closing the store.
 */
sqlite3_stmt *feature_stmt(const char *sql);

/** @brief Execute a fixed write on a reusable worker statement.
 * @param[in,out] slot Start at NULL. Use the same SQL on reuse. The caller
 * must finalize any prepared statement even on failure.
 * @param[in] sql Trusted SQL with one parameter per value.
 * @param[in] values Borrowed signed integers. Rebind every parameter on each call.
 * @param[in] count Number of values and statement parameters.
 * @return One on successful execution and reset. Zero to stop the pass on error.
 */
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

/** @brief Prepare a member preference query on a healthy store.
 * @param[in] sql Trusted SQL with placeholders for all input values.
 * @return Owned statement to finalize, or NULL on failure or unavailability.
 */
static inline sqlite3_stmt *feature_ready_stmt(const char *sql) {
    return feature_ready() ? feature_stmt(sql) : NULL;
}

/** @brief Prepare and bind the first numeric key without narrowing it.
 * @param[in] sql Trusted SQL on the open connection. No health check is performed.
 * @param[in] key Repository-validated key for the first parameter.
 * @return Owned statement to finalize, or NULL on preparation or binding failure.
 */
static inline sqlite3_stmt *feature_key_stmt(const char *sql, uint32_t key) {
    sqlite3_stmt *s = feature_stmt(sql);
    if (s && sqlite3_bind_int64(s, 1, key) != SQLITE_OK) {
        sqlite3_finalize(s);
        return NULL;
    }
    return s;
}

/** @brief Bind a numeric key only on an open and healthy store.
 * @param[in] sql Trusted SQL with a first numeric parameter.
 * @param[in] key Repository-validated numeric key.
 * @return Owned statement to finalize, or NULL on failure or unavailability.
 */
static inline sqlite3_stmt *feature_ready_key_stmt(const char *sql, uint32_t key) {
    return feature_ready() ? feature_key_stmt(sql, key) : NULL;
}

/** @brief Prepare repeated checkpoint lookups for one member and kind.
 * @param[in] user Nonzero member ID.
 * @param[in] kind Checkpoint type supporting scoped keys.
 * @return Owned reader or NULL on failure. Finalize on all paths before publishing results.
 */
sqlite3_stmt *feature_scoped_reader(uint32_t user, unsigned kind);

/** @brief Look up one checkpoint and reset the cursor for reuse.
 * @param[in] reader Borrowed scoped reader. The caller retains finalization responsibility.
 * @param[in] scope Borrowed, nonempty key validated by the repository.
 * @param[out] stamp Nonnegative checkpoint, zero for a missing row. Discard on failure.
 * @return One on a successful read and reset. Zero on failure. Stop and finalize on failure.
 */
int feature_read_scope(sqlite3_stmt *reader, const char *scope, uint64_t *stamp);

#endif
