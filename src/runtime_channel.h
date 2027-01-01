#ifndef LINER_RUNTIME_CHANNEL_H
#define LINER_RUNTIME_CHANNEL_H

/** @file
 * @brief Plain socket and SSH channel setup and scheduling for a borrowed connection.
 */
#include "runtime_peers.h"

/** Application work allowed after servicing the transport. */
typedef enum {
    RUNTIME_CHANNEL_CLOSED, /**< The caller must release the slot. */
    RUNTIME_CHANNEL_WAIT,   /**< Await SSH setup. Continue checking idle deadlines. */
    RUNTIME_CHANNEL_HELD,   /**< Run the application without consuming buffered input. */
    RUNTIME_CHANNEL_READY   /**< Run the application with input enabled. */
} RuntimeChannelStep;

/**
 * @brief Initialize the terminal of an attached slot before starting its session.
 * @param[in,out] c Caller-owned slot with a connected socket and stable buffer addresses.
 * @param[in,out] ssh SSH listener to accept from, or NULL for a plain socket.
 * @param[in] authenticate SSH authentication callback, unused for plain sockets.
 * @param[in] now Monotonic milliseconds at SSH acceptance, unused for plain sockets.
 * @param[in] mode Listener terminal mode. SSH always selects a plain terminal.
 * @param[in] encoding Initial encoding. RAW skips text converter setup.
 * @return Nonzero on success. On failure the caller still disposes of any partial
 *     terminal and accepted SSH handle as part of releasing the slot.
 */
int runtime_channel_open(Connection *c, LnSshServer *ssh, LnSshAuth authenticate, uint64_t now,
                         TerminalMode mode, TerminalEncoding encoding);

/**
 * @brief Exchange ready SSH data before processing controls and window changes.
 * @param[in,out] c Borrowed slot. Plain sockets perform no work until after poll.
 * @param[in] now Monotonic milliseconds for the SSH control pump.
 * @param[in,out] timeout_ms Poll budget. A control backlog reduces it to zero
 *     even when setup has not completed.
 * @return CLOSED requests teardown, WAIT defers application work, HELD permits
 *     application work without input, and READY also permits input.
 */
RuntimeChannelStep runtime_channel_prepare(Connection *c, uint64_t now, int *timeout_ms);

/**
 * @brief Select socket events for the next poll.
 * @param[in] c Borrowed slot. SSH monitors controls even while input is held.
 * @param[in] plan Plain socket read and write interests after the teardown check.
 * @return Native poll flags for this connection.
 */
short runtime_channel_interests(const Connection *c, ConnectionPollPlan plan);

/**
 * @brief Reject poll errors and perform plain socket I/O before honoring hangup.
 * @param[in,out] c Borrowed slot. SSH data exchange runs during preparation.
 * @param[in] events Native events returned by poll for this slot.
 * @return Zero to request teardown. The caller retains ownership in all cases.
 */
int runtime_channel_dispatch(Connection *c, short events);

#endif
