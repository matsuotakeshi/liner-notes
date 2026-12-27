#ifndef LINER_RUNTIME_INTERACTIVE_H
#define LINER_RUNTIME_INTERACTIVE_H

/** @file
 * @brief Scheduling of buffered terminal input and session binary frames.
 */
#include "runtime_peers.h"

/** Query before polling. Empty buffers or output pressure avoid querying the UI. */
int runtime_interactive_buffered(const Connection *connection);

/** Tick the session and handle at most one event. Pass zero for allow_input
 * while earlier transport controls are pending. Recheck readiness after the tick.
 * @return Nonzero to retain the connection and any unconsumed suffix. On zero
 * the event loop must drop the connection, including all buffered input.
 */
int runtime_interactive_advance(Connection *connection, uint64_t now, int allow_input);

#endif
