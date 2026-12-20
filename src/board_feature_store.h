#ifndef LINER_BOARD_FEATURE_STORE_H
#define LINER_BOARD_FEATURE_STORE_H

/** @file
 * @brief Private SQL access for repositories on the single board worker.
 * The settings database remains owned by board startup and shutdown.
 */
#include <sqlite3.h>

/** Execute trusted, static SQL on the open settings database. Return 1 on success. */
int feature_exec(const char *sql);

/** Prepare trusted SQL on the same connection. Bind all input values separately.
 * Return NULL on failure. The caller must finalize each returned statement. */
sqlite3_stmt *feature_stmt(const char *sql);

#endif
