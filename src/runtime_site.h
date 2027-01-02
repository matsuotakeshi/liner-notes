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

/** @brief Check the transfer helper, menus and member IDs before storage and limits.
 * Call after endpoint validation and before sizing the connection table.
 * Database shutdown, when needed, is registered for process exit.
 * @param[in] options Parsed site options. A later limits error does not
 *                    undo member ID setup or release database ownership.
 * @return Zero on success or exit status 2 on configuration failure.
 */
int runtime_site_prepare(const RuntimeOptions *options);

/** @brief Apply time zone and site text, open the optional vault and check site accounts.
 * @param[in] options Prepared site settings after the connection table is allocated.
 * @param[in] stop_handler Process-lifetime SIGINT and SIGTERM handler. May already
 *                         be installed if account checks fail.
 * @return Zero on success or exit status 2. No board worker has started yet.
 */
int runtime_site_load(const RuntimeOptions *options, void (*stop_handler)(int));

/** @brief Start the configured board and journals after SSH setup.
 * @param[in,out] options The derived chat path can point into this object.
 *                        Keep it at the same address for the rest of startup.
 * @return Zero on success, 1 for board or journal failure, 2 for path overflow.
 * @warning Journal open failures stop the board. A path error returns before
 *          opening chat, potentially with a running worker and an open ledger.
 *          Return to main for process exit on any failure.
 */
int runtime_site_start_board(RuntimeOptions *options);

/** @brief Close journals, worker and vault once after successful startup.
 * Close all connections and listeners first. Never use this for partial
 * startup cleanup because board shutdown can commit the working index.
 */
void runtime_site_close(void);

#endif
