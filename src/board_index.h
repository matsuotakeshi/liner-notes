#ifndef LINER_BOARD_INDEX_H
#define LINER_BOARD_INDEX_H

/** @file
 * @brief Private article and move indexes owned by the single board worker.
 * Startup, worker execution and shutdown after join serialize all access.
 */
#include "board_journal.h"
#include "board_thread.h"

/** @brief A validated move replayed at an article boundary. */
typedef struct {
    uint32_t root;    /**< First article of the thread or branch. */
    uint32_t from;    /**< Source board before the move. */
    uint32_t to;      /**< Destination board after the move. */
    uint32_t through; /**< Last article number present when the move was made. */
    char kind;        /**< M for a thread, S for a detached branch. */
} BoardMove;

/** @brief Queue one move in journal order, even before the article stream opens.
 * @param[in] move Borrowed validated entry copied on acceptance.
 * @return Nonzero if queued. Zero for a decreasing article boundary.
 */
int board_index_queue_move(const BoardMove *move);

/** @brief Apply moves at the current article count and leave future moves queued.
 * @return Nonzero when all due moves succeeded. Zero on inconsistent history.
 * @warning Failure can leave partial changes. During startup, abort replay and
 * discard the index. A live caller must propagate the move journal failure.
 */
int board_index_apply_moves(void);

/** @brief Acquire the journal and restore or rebuild the article index.
 * @param[in] path Borrowed journal path and base for the article and extras files.
 * @param[in,out] journal Caller-owned state. Close the journal even after failure.
 * @param[in] moves_fd Borrowed move descriptor used to check the checkpoint.
 * @return Nonzero if the index is ready. Zero on startup failure.
 * @note The startup owner must call board_index_discard() on failure.
 */
int board_index_open(const char *path, BoardJournal *journal, int moves_fd);

/** @brief Stage the index checkpoint before closing any source on clean shutdown.
 * @param[in] journal Borrowed article stream and layout.
 * @param[in] moves_fd Borrowed descriptor for move history.
 * @param[in] extras_fd Borrowed descriptor for article edits.
 */
void board_index_checkpoint(const BoardJournal *journal, int moves_fd, int extras_fd);

/** @brief Roll back a failed startup, including moves queued before board_index_open().
 * @post Borrowed cells are invalid. The caller still owns the source descriptors.
 */
void board_index_discard(void);

/** @brief Commit the working indexes and release thread state on orderly shutdown.
 * @post Borrowed cells are invalid. This does not close the article journal.
 */
void board_index_close(void);

/** @brief Index the next sequential record, including its search text and thread links.
 * @param[in] record Borrowed validated durable record. No spans are retained.
 * @param[in] offset Byte position of the record prefix in the article journal.
 */
void board_index_add(const BoardRecord *record, uint64_t offset);

/** @brief Look up a working cell without validating the article number.
 * @param[in] id Valid one-based article number.
 * @return Borrowed cell. Copy needed fields before other lookups can evict it.
 * @note Only worker code applying committed changes may modify the cell.
 */
Article *board_index_article(uint32_t id);

/** @brief Look up the current location of an indexed article.
 * @param[in] id One-based article number.
 * @return Current board number, or zero for an invalid article.
 */
uint32_t board_index_board_of(uint32_t id);

/** @brief Check the original board and prior locations for history validation.
 * @param[in] id One-based article number.
 * @param[in] board Board number from the historical record.
 * @return Nonzero when the location is confirmed. Zero also covers lookup failure.
 */
int board_index_was_on(uint32_t id, uint32_t board);

/** @brief Check availability along the indexed ancestor chain.
 * @param[in] id One-based article number.
 * @retval 1 Invalid article or concealed ancestry.
 * @retval 0 Visible ancestry. The caller still enforces board access.
 * @retval -1 Visibility lookup failed. Discard the response.
 */
int board_index_unavailable(uint32_t id);

#endif
