#ifndef LINER_RUNTIME_ZMODEM_H
#define LINER_RUNTIME_ZMODEM_H

/** @file
 * @brief Binary exchange and control flow for one active ZMODEM session.
 */
#include "runtime_peers.h"

/** Only an accepted request advances the helper's control queue. */
typedef enum {
    RUNTIME_ZMODEM_REJECTED,
    RUNTIME_ZMODEM_BUSY,
    RUNTIME_ZMODEM_QUEUED
} RuntimeZmodemRoute;

/** Borrow a single control line. Do not retain it or release the session. */
typedef RuntimeZmodemRoute (*RuntimeZmodemRequest)(const Session *session, int generation,
                                                   const char *line);

/**
 * @brief Advance one transfer, including any final quiet interval.
 * @param[in,out] connection Event-loop slot with the terminal, queues and helper state.
 * @param[in] now Monotonic time in milliseconds for this event-loop pass.
 * @param[in] allow_input Nonzero permits forwarding queued input outside a drain.
 * @param[in,out] launcher Shared source of helper settings and transfer generations.
 * @param[in] request Synchronous control submission. A busy worker leaves the
 *     line pending without blocking binary input.
 * @return Nonzero to keep the connection. On zero the event loop still owns
 *     the connection and helper and must disconnect the session.
 */
int runtime_zmodem_advance(Connection *connection, uint64_t now, int allow_input,
                           RuntimeTransferLauncher *launcher, RuntimeZmodemRequest request);

#endif
