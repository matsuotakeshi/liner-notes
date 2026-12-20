#ifndef LINER_BOARD_FEATURE_STORE_H
#define LINER_BOARD_FEATURE_STORE_H

/** @file
 * @brief Private SQL access for repositories on the single board worker.
 * The settings database remains owned by board startup and shutdown.
 */
#include <stddef.h>
#include <sqlite3.h>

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

/** Prepare a member preference query only on a healthy connection.
 * Recovery code may still need feature_stmt() while the store is unhealthy. */
static inline sqlite3_stmt *feature_ready_stmt(const char *sql) {
    return feature_ready() ? feature_stmt(sql) : NULL;
}

#endif
