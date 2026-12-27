#ifndef LINER_RUNTIME_CHANNEL_H
#define LINER_RUNTIME_CHANNEL_H

/** @file
 * @brief Plain socket and SSH channel setup and scheduling for a borrowed connection.
 */
#include "runtime_peers.h"

typedef enum {
    RUNTIME_CHANNEL_CLOSED, /**< The caller must release the slot. */
    RUNTIME_CHANNEL_WAIT,   /**< Await SSH setup. Continue checking idle deadlines. */
    RUNTIME_CHANNEL_HELD,   /**< Run the application without consuming buffered input. */
    RUNTIME_CHANNEL_READY   /**< Run the application with input enabled. */
} RuntimeChannelStep;

/**
 * Initialize an attached connection before starting its session.
 * SSH uses a plain terminal regardless of the listener mode. Only SSH uses
 * authenticate and the timestamp. RAW does not install a text converter.
 * @return Nonzero on success. On failure the caller must dispose of the
 * connection, including any accepted SSH handle and partial terminal.
 */
int runtime_channel_open(Connection *c, LnSshServer *ssh, LnSshAuth authenticate, uint64_t now,
                          TerminalMode mode, TerminalEncoding encoding);

/** Before application work, exchange SSH data and apply pending window changes.
 * A control backlog sets *timeout_ms to zero even before the channel is ready.
 * Plain socket data is exchanged after poll and requires no preparation.
 */
RuntimeChannelStep runtime_channel_prepare(Connection *c, uint64_t now, int *timeout_ms);

/** Select native poll flags. SSH must receive controls even when data is paused. */
short runtime_channel_interests(const Connection *c, ConnectionPollPlan plan);

/** Handle readiness after poll. Finish plain socket I/O before honoring a hangup.
 * @return Zero to request teardown. The caller retains ownership in all cases.
 */
int runtime_channel_dispatch(Connection *c, short events);

#endif
