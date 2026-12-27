#ifndef LINER_RUNTIME_DOOR_H
#define LINER_RUNTIME_DOOR_H

/** @file
 * @brief Session handoff to and from a Door owned by a runtime slot.
 */
#include "runtime_peers.h"

/** Complete a worker-approved list or launch using the worker's level.
 * A launch requires the original transport. Check session state again before
 * sampling the clock. Door Core and the platform launcher retain admission.
 */
void runtime_door_result(const RuntimePeers *peers, BoardResult *result,
                         uint64_t (*now_ms)(void));

/** Advance one active Door under input and output pressure.
 * @return Nonzero to retain the connection, including a return to the BBS.
 * On zero the event loop still owns disconnect and Door cleanup.
 */
int runtime_door_advance(Connection *connection, uint64_t now, int allow_input);

/** Release the Door handle, if any, without returning to the BBS prompt. */
void runtime_door_stop(Connection *connection);

#endif
