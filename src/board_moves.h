#ifndef LINER_BOARD_MOVES_H
#define LINER_BOARD_MOVES_H

/** @file
 * @brief Private move history owned by the single board worker.
 */

/** Lock the sidecar and queue its records before opening the article index.
 * A failed replay is fatal to startup. */
int board_moves_open(const char *path);

/** Borrow the journal descriptor for index verification or checkpointing.
 * Return -1 if the journal is closed or a move could not be committed. */
int board_moves_descriptor(void);

/** Release the move journal after checkpointing and before closing the index. */
void board_moves_close(void);

#endif
