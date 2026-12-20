#ifndef LINER_BOARD_STORE_H
#define LINER_BOARD_STORE_H

/** @file
 * @brief Private article storage. Only the single board worker or its
 * startup/shutdown owner may use these operations.
 */
#include <stdint.h>

/** Acquire the journal and restore the index. Borrow moves_fd for the open.
 * A failed startup is fatal. Pair each successful open with board_store_close. */
int board_store_open(const char *path, int moves_fd);

/** Restore edited titles, authors and local quotas once after extras_open. */
void board_store_restore_metadata(void);

/** Refresh display titles after settings and link recovery, without reindexing. */
void board_store_refresh_titles(void);

/** Save the index before releasing the move and extra journals on clean shutdown. */
void board_store_checkpoint(int moves_fd);

/** Release the journal and per-author counters. The startup owner closes
 * the working index separately only on normal shutdown, since it commits. */
void board_store_close(void);

/** Clear the job's read status. Journal failure stays sticky across requests. */
void board_store_begin_job(void);

/** A failed read or visibility lookup invalidates the whole job response. */
int board_store_read_failed(void);

/** Check the original linked article against borrowed recovery data.
 * Pass NULL for title when it can be revised. Return 1 on match, 0 on
 * mismatch and -1 on read failure. The caller must check board membership. */
int board_store_matches(uint32_t id, uint32_t parent, uint64_t created, const char *alias,
                        const char *title, const char *hash);

/** Worker settings hooks implemented by the owner of the settings database.
 * A failed guest lookup returns zero and marks the settings as broken. */
unsigned board_guest_posting(uint32_t board);

/** Return zero after a failed settings lookup, even when no guest check was needed. */
int board_settings_healthy(void);

#endif
