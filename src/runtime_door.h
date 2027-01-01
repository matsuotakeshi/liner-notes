#ifndef LINER_RUNTIME_DOOR_H
#define LINER_RUNTIME_DOOR_H

/** @file
 * @brief Session handoff to and from a Door owned by a runtime slot.
 */
#include "runtime_peers.h"

/**
 * @brief Complete a worker-approved catalog request or attempt a Door launch.
 * @param[in] peers Borrowed slot table. A launch requires the original transport
 *     and a fresh session check. Door Core and the launcher retain admission.
 * @param[in,out] result Worker result with the approved level. A list uses the
 *     same filtered catalog for typed and RAW output. A rejected launch on an
 *     attached slot records a failure in the result.
 * @param[in] now_ms Monotonic millisecond clock sampled only for a launch after
 *     the session check.
 */
void runtime_door_result(const RuntimePeers *peers, BoardResult *result, uint64_t (*now_ms)(void));

/**
 * @brief Advance one active Door under input and output pressure.
 * @param[in,out] connection Slot owning the Door. Normal return clears typeahead
 *     and restores terminal text mode before handing control back to the session.
 * @param[in] now Monotonic milliseconds for input activity and the Door pump.
 * @param[in] allow_input Zero to defer forwarding buffered input to the Door.
 * @return Nonzero to retain the connection, including a return to the BBS.
 *     On zero the event loop still owns disconnect and Door cleanup.
 */
int runtime_door_advance(Connection *connection, uint64_t now, int allow_input);

/**
 * @brief Release the Door handle without returning to the BBS prompt.
 * @param[in,out] connection Borrowed slot whose Door pointer is cleared.
 */
void runtime_door_stop(Connection *connection);

#endif
