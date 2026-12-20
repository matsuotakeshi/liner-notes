#ifndef LINER_BOARD_MANAGEMENT_H
#define LINER_BOARD_MANAGEMENT_H

/** @file
 * @brief Board policy and topology requests on the single board worker.
 */
#include "operation.h"

/** Route a borrowed board request after session validation. The Core checks
 * authority and supplies the typed outcome for the caller-owned result. */
void board_management_execute(const BoardRequest *q, BoardResult *r);

/** Handle a move or deletion. Only the explicit tree deletion route passes
 * cascade enabled. The caller retains both request and result. */
void board_management_topology(const BoardRequest *q, uint32_t board, int cascade, BoardResult *r);

#endif
