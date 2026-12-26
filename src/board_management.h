#ifndef LINER_BOARD_MANAGEMENT_H
#define LINER_BOARD_MANAGEMENT_H

/** @file
 * @brief Board policy and topology requests on the single board worker.
 */
#include "operation.h"

/** Route a borrowed board request after session validation. The Core checks
 * authority and supplies the typed outcome for the caller-owned result. */
void board_management_execute(const BoardRequest *q, BoardResult *r);

/** Route guest posting, attribution, tree deletion and group changes to Core. */
void board_management_change(const BoardRequest *q, BoardResult *r);

#endif
