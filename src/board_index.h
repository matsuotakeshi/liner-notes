#ifndef LINER_BOARD_INDEX_H
#define LINER_BOARD_INDEX_H

/** @file
 * @brief Private article and move indexes owned by the single board worker.
 * Access is serialized by startup, the worker queue and shutdown after join.
 */
#include "board_journal.h"
#include "board_thread.h"

typedef struct {
    uint32_t root, from, to, through;
    char kind;
} BoardMove;

/** Copy a validated move in journal order. Reject a decreasing article boundary. */
int board_index_queue_move(const BoardMove *move);

/** Apply queued moves at the current article boundary. Stop on inconsistent history. */
int board_index_apply_moves(void);

/** Open the working index and lock journal. Borrow moves_fd for cache verification.
 * Startup failure is fatal. The caller closes the journal even on failure. */
int board_index_open(const char *path, BoardJournal *journal, int moves_fd);

/** Save a checkpoint on clean shutdown while all three sources are still open. */
void board_index_checkpoint(const BoardJournal *journal, int moves_fd, int extras_fd);

/** Roll back a failed startup, including moves queued before board_index_open. */
void board_index_discard(void);

/** Commit both indexes and release derived thread state after normal shutdown. */
void board_index_close(void);

/** Publish the next sequential, validated and durable record at its byte offset. No spans are retained. */
void board_index_add(const BoardRecord *record, uint64_t offset);

/** Borrow a cell by valid one-based ID. Do not retain it across index walks or close.
 * Only worker code applying committed changes may modify the cell. */
Article *board_index_article(uint32_t id);

/** Return the current board or zero for an invalid ID. */
uint32_t board_index_board_of(uint32_t id);

/** Check the original board and prior locations for history validation. */
int board_index_was_on(uint32_t id, uint32_t board);

/** Return 1 for concealed ancestry, 0 for visible or -1 on lookup failure. */
int board_index_unavailable(uint32_t id);

#endif
