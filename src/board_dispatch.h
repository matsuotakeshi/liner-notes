#ifndef LINER_BOARD_DISPATCH_H
#define LINER_BOARD_DISPATCH_H

/** @file
 * @brief Private routing boundary on the single board worker.
 */
#include "operation.h"

/** @brief Initialize a reply and route one operation, preserving routing on rejection.
 * @param[in] q Borrowed request for the duration of dispatch.
 * @param[out] r Caller-owned result including possible failure or deferral.
 * @note The job owner still handles access logs, completion and credential cleanup.
 */
void board_dispatch_request(const BoardRequest *q, BoardResult *r);

/** @brief Run a conference request on the feature store owner's connection.
 * @param[in] q Borrowed request with session and account claims to recheck.
 * @param[in,out] r Initialized reply receiving the conference page and failure flag.
 * @note The database handle remains private to the worker.
 */
void board_dispatch_conference(const BoardRequest *q, BoardResult *r);

#endif
