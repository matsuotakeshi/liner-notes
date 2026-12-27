#ifndef LINER_RUNTIME_DEADLINES_H
#define LINER_RUNTIME_DEADLINES_H

/** @file
 * @brief Apply Connection Core deadlines to one live session in the event loop.
 */
#include "runtime_peers.h"

/** Check the session limit and pending close before advancing the channel.
 * Refresh input activity while a worker or transfer still occupies the session.
 * @param now Monotonic milliseconds shared by this pass.
 * @return Zero to drop the slot immediately, without dispatch or an idle check.
 */
int runtime_check_session_time(Connection *connection, const ConnectionPolicy *policy,
                               uint64_t now);

/** Sample the session again after dispatch. On idle expiry, queue the final
 * notice before setting closing so the event loop can drain pending output.
 * @param now The same monotonic time as the session check.
 * @return Zero if notice delivery failed. Drop the slot without retrying.
 */
int runtime_check_idle_time(Connection *connection, const ConnectionPolicy *policy, uint64_t now);

#endif
