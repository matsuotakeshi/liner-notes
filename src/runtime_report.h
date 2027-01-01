#ifndef LINER_RUNTIME_REPORT_H
#define LINER_RUNTIME_REPORT_H

/** @file
 * @brief Read-only projection of live slots for deadlines and connection reports.
 */
#include "runtime_peers.h"

/**
 * @brief Sample a connection for deadline checks and status reports.
 * @param[in] connection Live event-loop slot borrowed without consuming input.
 * @return A snapshot by value. Either secret UI input or an SSH transport
 * that is not ready for terminal traffic sets the secret flag.
 */
ConnectionState runtime_connection_state(const Connection *connection);

/**
 * @brief Report attached connections in ascending slot order.
 * @param[in] peers Borrowed event-loop table, stable during this traversal.
 * @param[in,out] result Authorized worker reply. Structured output updates
 * the page and preserves text. RAW output updates text and preserves the page.
 * @param[in] now_ms Monotonic clock sampled separately for elapsed and idle
 * time in each row. The callback returns milliseconds.
 * @pre The worker has authorized the connection list for this requester.
 * @post On RAW overflow, feedback marks failure and an error replaces the
 * entire report. No pointer to a connection is retained.
 */
void runtime_report_connections(const RuntimePeers *peers, BoardResult *result,
                                uint64_t (*now_ms)(void));

#endif
