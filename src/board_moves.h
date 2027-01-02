#ifndef LINER_BOARD_MOVES_H
#define LINER_BOARD_MOVES_H

/** @file
 * @brief Private move history owned by the single board worker.
 */

/** @brief Lock and replay the move sidecar before opening the article index.
 * @param[in] path Borrowed article journal path used to derive the sidecar name.
 * @return Nonzero when all moves have been queued. Zero on fatal startup failure.
 * @note On failure, close the journal and discard any moves already queued in the index.
 */
int board_moves_open(const char *path);

/** @brief Obtain the move source for checkpoint verification or creation.
 * @return Borrowed descriptor until close, or -1 when closed or broken.
 */
int board_moves_descriptor(void);

/** @brief Release the move journal after checkpointing or during startup rollback.
 * @note The index owner releases queued move records independently.
 */
void board_moves_close(void);

#endif
