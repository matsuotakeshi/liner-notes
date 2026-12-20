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

/** Handle services tied to private board stores after session validation.
 * A rejected operation is handled. Return zero only for an unrelated operation.
 */
int board_store_service(const BoardRequest *q, BoardResult *r);

#endif
