#ifndef LINER_BOARD_DISPATCH_H
#define LINER_BOARD_DISPATCH_H

/** @file
 * @brief Private routing boundary on the single board worker.
 */
#include "operation.h"

/** Initialize the caller's result and dispatch one borrowed request.
 * The job owner still handles access logs, completion and credential cleanup.
 */
void board_dispatch_request(const BoardRequest *q, BoardResult *r);

/** Check policy, feature and journal health without exposing store handles. */
int board_policy_storage_healthy(void);

/** Pass a validated conference request to the adapter on the owner's connection.
 * The dispatcher must not retain or expose the database handle. */
void board_dispatch_conference(const BoardRequest *q, BoardResult *r);

#endif
