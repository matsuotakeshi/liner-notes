#ifndef LINER_BOARD_STORE_H
#define LINER_BOARD_STORE_H

/** @file
 * @brief Private article storage. Only the single board worker or its
 * startup and shutdown owner may use these operations.
 */
#include <stdint.h>

/** @brief Acquire the journal and restore the article index.
 * @param[in] path Borrowed journal path and base for related files.
 * @param[in] moves_fd Borrowed move descriptor used during checkpoint verification.
 * @return Nonzero on success. Zero on fatal startup failure with the journal closed.
 * @note The startup owner must still discard the working indexes after failure.
 */
int board_store_open(const char *path, int moves_fd);

/** @brief Apply edited titles and authors and count local posts by final author.
 * @pre Run once after opening the article index and edits.
 */
void board_store_restore_metadata(void);

/** @brief Refresh display titles after settings and link recovery without reindexing. */
void board_store_refresh_titles(void);

/** @brief Attempt a checkpoint on clean shutdown unless journal failure was latched.
 * @param[in] moves_fd Borrowed move descriptor. Keep article, move and edit streams open.
 */
void board_store_checkpoint(int moves_fd);

/** @brief Release the journal and clear per-author counters and failure flags.
 * @note The owner separately commits or discards the working indexes.
 */
void board_store_close(void);

/** @brief Reset the job's read status without clearing a latched journal failure. */
void board_store_begin_job(void);

/** @brief Check whether the owner must discard the current job's response.
 * @return Nonzero after a failed body read or visibility lookup in this job.
 */
int board_store_read_failed(void);

/** @brief Compare an indexed article with a linked recovery record.
 * @param[in] id Local article number.
 * @param[in] parent Expected parent number, zero for a root.
 * @param[in] created Expected creation time in seconds.
 * @param[in] alias Borrowed NUL-terminated author alias.
 * @param[in] title Borrowed NUL-terminated title or NULL to ignore revisions.
 * @param[in] hash Borrowed NUL-terminated expected body digest.
 * @retval 1 All requested fields match.
 * @retval 0 Missing article, mismatch or digest computation failure.
 * @retval -1 The job's read status indicates failure.
 * @note The caller must check board membership separately.
 */
int board_store_matches(uint32_t id, uint32_t parent, uint64_t created, const char *alias,
                        const char *title, const char *hash);

/** @brief Read the guest posting setting for a board.
 * @param[in] board One-based board number.
 * @return Stored value or zero for an absent setting or failed lookup.
 * @note Check board_settings_healthy() to distinguish a storage failure.
 */
unsigned board_guest_posting(uint32_t board);

/** @brief Check the worker's settings failure latch.
 * @return Nonzero while no failure is latched. This does not probe the database.
 */
int board_settings_healthy(void);

#endif
