#ifndef LINER_RUNTIME_TRANSFER_H
#define LINER_RUNTIME_TRANSFER_H

/** @file
 * @brief Lifetime of one connection's transfer helper, including its quiet interval.
 */
#include "connection_core.h"
#include "session.h"
#include "terminal.h"
#include "zmodem_host.h"

/** Shared across connections for the lifetime of the listener. The path
 * borrows argv storage. Use the actual bound port, even for SSH sessions.
 */
typedef struct {
    const char *helper;  /**< Borrowed helper path from the launch options. */
    unsigned port;       /**< Actual bound port for the control connection. */
    int next_generation; /**< Starts at one. Failed launches consume a generation. */
} RuntimeTransferLauncher;

/** Zero-initialize on attachment. Only the event loop owns this state.
 * The host may survive completion until a personal payload has been offered.
 */
typedef struct {
    SessionTransferOwner owner;    /**< Session identity captured at launch. */
    ZHost *host;                   /**< Owned helper or NULL after release. */
    int generation;                /**< Reject control replies from earlier transfers. */
    int success;                   /**< Completion status, subject to personal payload delivery. */
    ZHostReceipt receipt;          /**< Snapshot taken before releasing the helper. */
    ConnectionTransferDrain drain; /**< Quiet interval before returning to text mode. */
} RuntimeTransfer;

/** Next action for the event loop after a launch or pump attempt. */
typedef enum {
    RUNTIME_TRANSFER_READY,
    RUNTIME_TRANSFER_DRAINING,
    RUNTIME_TRANSFER_DISCONNECT
} RuntimeTransferStep;

/**
 * @brief Release a live helper without delivering a pending payload.
 * @param[in,out] transfer Connection state whose host pointer is cleared.
 */
void runtime_transfer_stop(RuntimeTransfer *transfer);

/**
 * @brief Keep the live helper or start one outside any drain.
 * @param[in,out] transfer Connection state that owns the helper and its generation.
 * @param[in] session Supplies the transfer owner, requested mode and personal source.
 * @param[in,out] launcher Shared across slots. Only a new attempt consumes a generation.
 * @param[in] now Monotonic time in milliseconds, also used if startup fails.
 * @return READY to pump, DRAINING to start discarding input on the next pass,
 *     or DISCONNECT if a new generation cannot be assigned.
 */
RuntimeTransferStep runtime_transfer_ensure(RuntimeTransfer *transfer, const Session *session,
                                            RuntimeTransferLauncher *launcher, uint64_t now);

/**
 * @brief Pump the live helper and report final progress before starting a drain.
 * @param[in,out] transfer Owns the helper and saves the completion receipt.
 * @param[in] session Supplies the receive mode and progress notice settings.
 * @param[in] write Synchronous sink for binary output and progress notices.
 * @param[in] context Borrowed argument passed to the sink.
 * @param[in] now Monotonic time in milliseconds for the pump and drain start.
 * @return READY permits control requests and input. On DRAINING discard the
 *     current input buffer. On DISCONNECT the caller owns teardown.
 */
RuntimeTransferStep runtime_transfer_pump(RuntimeTransfer *transfer, const Session *session,
                                          ByteSink write, void *context, uint64_t now);

/**
 * @brief Advance an active drain after discarding trailing input.
 * @param[in,out] transfer Holds the drain timestamps, receipt and any pending payload.
 * @param[in,out] session Receives the completion result when the quiet interval ends.
 * @param[in,out] terminal Leaves binary mode before delivery to the session.
 * @param[in] now Monotonic time in milliseconds, no earlier than the previous step.
 * @param[in] discarded Nonzero if the caller discarded bytes in this pass.
 * @return Zero on timeout (disconnect), nonzero while waiting or after delivery.
 */
int runtime_transfer_drain(RuntimeTransfer *transfer, Session *session, Terminal *terminal,
                           uint64_t now, int discarded);

/**
 * @brief Deliver a control reply after the caller checks the live session.
 * @param[in,out] transfer Only a matching live helper can receive the reply.
 * @param[in,out] session Records the download on a matching, successful response.
 * @param[in] reply Borrowed worker result, including its transfer generation.
 * @return Nonzero for stale or delivered replies. A revoked matching reply
 *     or failed delivery returns zero to request disconnection.
 */
int runtime_transfer_reply(RuntimeTransfer *transfer, Session *session, const BoardResult *reply);

#endif
