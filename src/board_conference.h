#ifndef LINER_BOARD_CONFERENCE_H
#define LINER_BOARD_CONFERENCE_H

/** @file
 * @brief Private bridge between the board worker and line conferences or TOPIC.
 */
#include "operation.h"

/** @brief Compare the supplied identity with the live slot under the board queue lock.
 * @param[in] actor Borrowed session, slot, account and authentication generation.
 * @return Nonzero if the slot is in range and all stored fields match.
 * @note Equality alone does not grant membership or establish an authenticated identity.
 */
int board_conference_current(const ConferenceActor *actor);

/** @brief Execute a conference request synchronously on the board worker.
 * @param[in] db Worker-owned feature database or NULL when unavailable.
 * @param[in] q Borrowed request including the current actor claims.
 * @param[in,out] r Initialized caller-owned reply. On rejection the conference page
 * carries the action and status only and the failure flag is set.
 */
void board_conference_execute(sqlite3 *db, const BoardRequest *q, BoardResult *r);

#endif
