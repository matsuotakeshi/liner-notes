#ifndef BOARD_H
#define BOARD_H

/** @file
 * @brief Runtime entry points for board stores, workers and completion delivery.
 *
 * The main loop owns startup, submission, polling and shutdown. Start only once
 * per process. Stop submitting before shutdown. A failed startup ends the run.
 * The worker threads can signal the loop through board_completion_notify().
 */
#include "operation.h"
#include "board_features.h"

/** @brief Start the configured stores and workers without an administrator file.
 * @param[in] path Borrowed board journal path and base for its sidecars.
 * @param[in] members Borrowed member journal path or NULL to omit it.
 * @param[in] catalog Borrowed catalog path or NULL for the default board.
 * @return Same result as board_start_config() with a NULL admins argument.
 */
int board_start(const char *path, const char *members, const char *catalog);

/** @brief Replace the board-to-connector account map before startup.
 * @param[in] path Borrowed path to a file of board and account numbers.
 * @return Nonzero after a complete read. Zero on open, read or validation failure.
 * @warning Abort startup on failure. A prefix of the map may have been read.
 */
int board_link_config(const char *path);

/** @brief Open the journals and publish the running state after both workers start.
 * @param[in] path Borrowed board journal path and base for its sidecars.
 * @param[in] members Borrowed member journal path or NULL to omit it.
 * @param[in] catalog Borrowed catalog path or NULL for the default board.
 * @param[in] admins Borrowed administrator file path or NULL. A file requires members.
 * @retval 1 Both workers are ready. Call board_stop() after use.
 * @retval 0 Startup failed. No worker remains to be joined by the caller.
 * @note Startup cleanup does not undo durable changes or permit an in-process restart.
 */
int board_start_config(const char *path, const char *members, const char *catalog,
                       const char *admins);

/** @brief Queue a disconnect preference save without reserving a reply slot.
 * @param[in] request Borrowed preference request copied before a successful enqueue.
 * @retval 1 Queued or nothing to save because the worker is down or the user is zero.
 * @retval 0 The save could not be allocated.
 * @note No completion is returned. Queue acceptance does not confirm persistence.
 */
int board_save_disconnect(const BoardRequest *request);

/** @brief Try to enqueue an ordinary request without waiting for a free slot.
 * @param[in] request Borrowed request copied into a slot on acceptance.
 * @return Nonzero if queued. Zero if stopped or full. Authorization occurs later.
 */
int board_submit(const BoardRequest *request);

/** @brief Replace the live conference identity for a connection under the queue lock.
 * @param[in] slot Zero-based connection slot. Out-of-range slots are ignored.
 * @param[in] session Connection generation, zero when clearing the identity.
 * @param[in] user Member number, zero when clearing the identity.
 * @param[in] epoch Authentication generation, zero when clearing the identity.
 * @note Ignored while the workers are unavailable.
 */
void board_conference_session(int slot, unsigned long session, uint32_t user, uint32_t epoch);

/** @brief Take one ready board reply, falling back to the vault queue.
 * @param[out] result Caller-owned copy. Unchanged if no reply was taken.
 * @return Nonzero for any collected reply, including errors. Zero if stopped or empty.
 * @note Slots are polled in index order. Recheck the destination session before delivery.
 */
int board_poll(BoardResult *result);

/** @brief Expose the completion channel to the socket loop.
 * @return Borrowed read descriptor until channel close, or -1 when unavailable.
 * @note Windows uses timed polling and always returns -1.
 */
int board_completion_fd(void);

/** @brief Consume wakeup bytes without removing any queued results.
 * @note Call board_poll() until empty even if only one wakeup was received.
 */
void board_completion_drain(void);

/** @brief Signal possible work without blocking either producer.
 * @note Wakeups may coalesce. Does nothing without a completion channel.
 */
void board_completion_notify(void);

/** @brief Join the board worker, stop the vault worker and release the stores.
 * @note Ignored when stopped. Collect needed replies beforehand.
 */
void board_stop(void);

/** @brief Disable a station feature before starting the workers.
 * @param[in] name Borrowed case-sensitive feature name.
 * @return Nonzero for chat, mail or vault, including an already disabled feature.
 */
int board_disable_feature(const char *name);
#endif
