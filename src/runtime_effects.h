#ifndef LINER_RUNTIME_EFFECTS_H
#define LINER_RUNTIME_EFFECTS_H

/** @file
 * @brief Event-loop delivery of committed changes to connected sessions.
 */
#include "runtime_peers.h"

/**
 * @brief Discard queued traffic and partial input before revoking a session.
 * @param[in,out] connection Borrowed connection to revoke. The event loop
 * remains responsible for transport teardown and slot release.
 */
void runtime_revoke_connection(Connection *connection);

/**
 * @brief Apply mail, chat and account changes before the requester sees a reply.
 * @param[in] peers Borrowed slot table. Its live sessions can change even
 * if the original requester has disconnected or its slot has been reused.
 * @param[in,out] epochs Persistent account watermarks used to revoke stale sessions.
 * @param[in,out] result Borrowed worker reply. Increment the kick count for
 * each matching chat session. No pointer into the reply is retained.
 * @pre Call once after service actions for a non-transfer-control reply.
 * @note Session Core checks password ownership. Revocation leaves socket
 * teardown to the event loop.
 */
void runtime_apply_effects(const RuntimePeers *peers, SessionAccountEpochs *epochs,
                           BoardResult *result);

#endif
