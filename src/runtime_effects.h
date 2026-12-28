#ifndef LINER_RUNTIME_EFFECTS_H
#define LINER_RUNTIME_EFFECTS_H

/** @file
 * @brief Event-loop delivery of committed changes to connected sessions.
 */
#include "runtime_peers.h"

/** Erase queued traffic and the partial terminal line before session revocation. */
void runtime_revoke_connection(Connection *connection);

/** Apply mail, chat and account changes after service handling, before replying
 * to the requester. Excludes transfer control replies. The originating slot
 * may be vacant or reused. Session Core checks ownership and updates epochs.
 * Borrow the event loop's table and watermark storage. Update the kick count
 * in result without retaining the result or dropping any sockets.
 */
void runtime_apply_effects(const RuntimePeers *peers, SessionAccountEpochs *epochs,
                           BoardResult *result);

#endif
