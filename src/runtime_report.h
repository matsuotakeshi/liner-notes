#ifndef LINER_RUNTIME_REPORT_H
#define LINER_RUNTIME_REPORT_H

/** @file
 * @brief Read-only projection of live slots for deadlines and connection reports.
 */
#include "runtime_peers.h"

/** Sample session, UI and pending SSH authentication flags without consuming input. */
ConnectionState runtime_connection_state(const Connection *connection);

/** Project an already authorized connection list into the requested result format.
 * The event loop owns peers and result. The clock returns monotonic milliseconds.
 * Structured replies leave text untouched. RAW replies leave the page untouched
 * and mark failure instead of publishing a partial report on overflow.
 */
void runtime_report_connections(const RuntimePeers *peers, BoardResult *result,
                                uint64_t (*now_ms)(void));

#endif
