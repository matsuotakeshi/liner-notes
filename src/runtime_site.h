#ifndef LINER_RUNTIME_SITE_H
#define LINER_RUNTIME_SITE_H

/** @file
 * @brief One-shot startup stages for the local site.
 *
 * All stages borrow the same options and their strings until process exit.
 * Return immediately from main on a nonzero status. Earlier stages may have
 * configured global services and must not be retried in the same process.
 */
#include "runtime_options.h"

/** Check the transfer helper, menus and member IDs before storage and limits.
 * Call after endpoint validation and before sizing the connection table.
 * Database shutdown, when needed, is registered for process exit.
 * @return Zero on success or exit status 2 on configuration failure.
 */
int runtime_site_prepare(const RuntimeOptions *options);

/** Apply time zone and site text, open the optional vault and check site accounts.
 * @param options Prepared site settings after the connection table is allocated.
 * @param stop_handler Process-lifetime SIGINT and SIGTERM handler. May already
 *                     be installed if account checks fail.
 * @return Zero on success or exit status 2. No board worker has started yet.
 */
int runtime_site_load(const RuntimeOptions *options, void (*stop_handler)(int));

/** Start the configured board and journals after SSH setup, before announcing service.
 * @param options The default chat path may point into this object. Do not move it.
 * @return Zero on success, 1 for board or journal failure, 2 for path overflow.
 * Journal open failures stop the board. A path error exits without opening chat.
 */
int runtime_site_start_board(RuntimeOptions *options);

/** Close journals, worker and vault once, after all active connections and listeners
 * have been closed. Only for shutdown after successful startup.
 */
void runtime_site_close(void);

#endif
