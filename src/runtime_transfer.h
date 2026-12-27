#ifndef LINER_RUNTIME_TRANSFER_H
#define LINER_RUNTIME_TRANSFER_H

/** @file
 * @brief Lifetime of one connection's transfer helper, including its quiet interval.
 */
#include "connection_core.h"
#include "session.h"
#include "terminal.h"
#include "zmodem_host.h"

/** Zero-initialize on attachment. Only the event loop owns this state.
 * The host may survive completion until a personal payload has been offered.
 */
typedef struct {
    SessionTransferOwner owner;
    ZHost *host;
    int generation;
    int success;
    ZHostReceipt receipt;
    ConnectionTransferDrain drain;
} RuntimeTransfer;

typedef enum {
    RUNTIME_TRANSFER_READY,
    RUNTIME_TRANSFER_DRAINING,
    RUNTIME_TRANSFER_DISCONNECT
} RuntimeTransferStep;

/** Release a live helper, if any. On disconnect do not deliver a pending payload. */
void runtime_transfer_stop(RuntimeTransfer *transfer);

/** Start once with a fresh generation, outside any drain.
 * @return Nonzero if ready to pump. Zero enters drain without consuming input.
 */
int runtime_transfer_start(RuntimeTransfer *transfer, const Session *session, const char *helper,
                           unsigned port, int generation, uint64_t now);

/** Pump a live helper with a synchronous binary sink.
 * @return Only READY permits control requests and input. On DRAINING discard
 * the current input buffer. On DISCONNECT the caller owns teardown.
 */
RuntimeTransferStep runtime_transfer_pump(RuntimeTransfer *transfer, const Session *session,
                                          ByteSink write, void *context, uint64_t now);

/** Advance an active drain after discarding trailing input.
 * @param discarded Nonzero if the caller discarded bytes in this pass.
 * @return Zero on timeout (disconnect), nonzero while waiting or after delivery.
 */
int runtime_transfer_drain(RuntimeTransfer *transfer, Session *session, Terminal *terminal,
                           uint64_t now, int discarded);

/** Deliver a borrowed control reply after the caller checks the live session.
 * @return Nonzero for stale or delivered replies, zero to disconnect.
 */
int runtime_transfer_reply(RuntimeTransfer *transfer, Session *session, const BoardResult *reply);

#endif
