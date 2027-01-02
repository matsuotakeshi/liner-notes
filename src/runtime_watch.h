#ifndef LINER_RUNTIME_WATCH_H
#define LINER_RUNTIME_WATCH_H

/** @file
 * @brief Advance one live session and register its interests for this poll pass.
 */
#include "runtime_peers.h"
#include "runtime_poll.h"

/** Action for the cursor owner after advancing one slot. */
typedef enum {
    RUNTIME_WATCH_READY, /**< Registered. Continue with the next slot. */
    RUNTIME_WATCH_DROP,  /**< Disconnect this slot and continue. */
    RUNTIME_WATCH_FAILED /**< Stop preparation. The registered prefix remains valid. */
} RuntimeWatch;

/**
 * @brief Borrow the current slot only for this call. The cursor owner handles teardown.
 * @param poll Accumulated watches and timeout. Never reset or roll back the batch.
 * @param cursor Position of the live slot in the peer table.
 * @param now Monotonic timestamp shared by all sessions in this pass.
 * @param policy Station-wide duration and idle limits.
 * @param launcher Shared transfer generation and helper settings.
 * @return RUNTIME_WATCH_READY after registration, RUNTIME_WATCH_DROP to close this slot,
 *         or RUNTIME_WATCH_FAILED to stop preparing this poll batch.
 */
RuntimeWatch runtime_watch_session(RuntimePoll *poll, const ConnectionCursor *cursor, uint64_t now,
                                   const ConnectionPolicy *policy,
                                   RuntimeTransferLauncher *launcher);

#endif
