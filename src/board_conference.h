#ifndef LINER_BOARD_CONFERENCE_H
#define LINER_BOARD_CONFERENCE_H

/** @file
 * @brief Private bridge between the board worker and line conferences or TOPIC.
 */
#include "operation.h"

/** Compare the borrowed claims with the live slot under the board queue lock.
 * The board worker owns the slot table. This check does not grant membership.
 */
int board_conference_current(const ConferenceActor *actor);

/** Execute BOARD_CONFERENCE synchronously on the board worker.
 * The worker owns the feature database (NULL if unavailable), request and result.
 * On rejection the conference page carries the action and status only.
 */
void board_conference_execute(sqlite3 *db, const BoardRequest *q, BoardResult *r);

#endif
