#ifndef LINER_RUNTIME_DEADLINES_H
#define LINER_RUNTIME_DEADLINES_H

/** @file
 * @brief Apply Connection Core deadlines to one live session in the event loop.
 */
#include "runtime_peers.h"

/**
 * @brief Check the session limit and pending close before advancing the channel.
 * Refresh input activity while a worker or transfer still occupies the session.
 * @param connection Live slot before channel advancement. Its clock may change.
 * @param policy Station limits used even while a transfer is active.
 * @param now Monotonic milliseconds shared by this pass.
 * @return Zero to drop the slot immediately, without dispatch or an idle check.
 */
int runtime_check_session_time(Connection *connection, const ConnectionPolicy *policy,
                               uint64_t now);

/**
 * @brief If an idle action is due, sample the session again after dispatch.
 * Queue the final notice before setting closing so the loop can drain output.
 * @param connection Live slot after dispatch. A final notice can start output drain.
 * @param policy Station limits for idle warning and closure.
 * @param now The same monotonic time as the session check.
 * @return Zero if notice delivery failed. Drop the slot without retrying.
 */
int runtime_check_idle_time(Connection *connection, const ConnectionPolicy *policy, uint64_t now);

#endif
