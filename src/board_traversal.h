#ifndef LINER_BOARD_TRAVERSAL_H
#define LINER_BOARD_TRAVERSAL_H

/** @file
 * @brief Note browsing, scan lists and related preferences for the single board worker.
 * The worker owns both arguments. No request or result pointer escapes the call.
 * Each entry point consumes its operation even when the Core rejects it.
 */
#include "operation.h"

/** Handle BOARD_NOTE_VIEW, including MMM rules and the separate BIG-Model list. */
void board_note_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_WWIV, keeping the menu flags independent of the file date. */
void board_wwiv_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_ERIKA, including append pages and the member's display mode. */
void board_erika_execute(const BoardRequest *request, BoardResult *result);

#endif
