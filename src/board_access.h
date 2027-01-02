#ifndef LINER_BOARD_ACCESS_H
#define LINER_BOARD_ACCESS_H

/** @file
 * @brief Private access journal operations on the single board worker.
 */
#include <stdint.h>

/** @brief Lock and replay the access journal before opening the article index.
 * @param[in] path Borrowed article journal path used to derive the sidecar name.
 * @return Nonzero on success. Zero after cleanup on open or replay failure.
 * @note Validate retained locations only after article and move replay.
 */
int board_access_open(const char *path);

/** @brief Check each retained access against known article locations.
 * @return Nonzero if all locations are confirmed, including an empty history.
 */
int board_access_validate_history(void);

/** @brief Enforce retention without waiting for a full batch of excess rows.
 * @return Nonzero on success or when no rewrite was needed. Zero on failure.
 * @note Replacement may already have occurred. Check board_access_take_refresh().
 */
int board_access_compact(void);

/** @brief Read the access journal's sticky failure state.
 * @return Nonzero when the journal is marked broken.
 */
int board_access_broken(void);

/** @brief Release the journal, disposable index, counters and pending refresh. */
void board_access_close(void);

/** @brief Record a completed operation and apply any due retention.
 * @param[in] kind R for a read or P for a post.
 * @param[in] article Valid one-based article number used to look up the current board.
 * @param[in] user Actor number recorded with the event, including zero.
 * @return Nonzero on success or when logging is disabled for this board.
 * @warning Zero can follow a durable append. A post is already stored at this point.
 */
int board_access_record(char kind, uint32_t article, uint32_t user);

/** @brief Consume the pending access-history refresh, even after a failed operation.
 * @return Nonzero once per pending refresh. A second call returns zero until set again.
 */
int board_access_take_refresh(void);

#endif
