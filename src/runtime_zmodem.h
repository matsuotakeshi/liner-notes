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

/** Advance one transfer, including any final quiet interval.
 * A busy worker does not prevent binary input. On zero the event loop
 * still owns the connection and helper and must disconnect the session.
 */
int runtime_zmodem_advance(Connection *connection, uint64_t now, int allow_input,
                           RuntimeTransferLauncher *launcher, RuntimeZmodemRequest request);

#endif
