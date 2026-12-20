#ifndef LINER_BOARD_ARTICLE_H
#define LINER_BOARD_ARTICLE_H

/** @file
 * @brief Article operations private to the single board worker.
 * The caller owns the request and result for the duration of each job.
 */
#include "operation.h"

/** Handle board discovery, audit, posting, drafts, reading and moderation.
 * Draft status and deletion are account operations. Resume checks the saved
 * board and parent in Article Core, independent of the current board.
 */
void board_article_execute(const BoardRequest *q, BoardResult *r);

/** Return 1 for an article action of Z, including a rejected request.
 * Return 0 without modifying the result for profile and unknown actions.
 */
int board_article_extra(const BoardRequest *q, BoardResult *r);

#endif
