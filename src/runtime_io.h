#ifndef LINER_RUNTIME_IO_H
#define LINER_RUNTIME_IO_H

/** @file
 * @brief Per-connection byte buffers shared by plain sockets and SSH channels.
 */
#include "app_limits.h"
#include "connection_core.h"
#include "content_limits.h"
#include "runtime_socket.h"
#include "ssh_transport.h"

/** Zero-initialize in a stable slot before passing its address to a terminal.
 * The event loop may inspect the received prefix and unsent byte count.
 * Keep this object off the stack. Neither the session nor the transport owns it.
 */
typedef struct {
    /** Confirmed bytes received during this connection. */
    uint64_t rx_bytes, tx_bytes; /**< Confirmed bytes sent during this connection. */
    size_t used;                 /**< Length of the received prefix. */
    ConnectionOutput pending;    /**< Unsent range and extent to erase on discard. */
    /** Transport input, including bytes waiting for a consumer. */
    unsigned char input[INPUT_LINE_MAX + 4096];
    /** Output storage shared by the terminal and binary pumps. */
    unsigned char output[CONTENT_DISPLAY * 2];
} RuntimeIo;

/**
 * @brief Check the common output threshold for UI, Door and transfer producers.
 * @param[in] io Borrowed connection buffers.
 * @return Nonzero at or below half capacity. A specific write must still fit.
 */
static inline int runtime_io_output_ready(const RuntimeIo *io) {
    return connection_output_ready(io->pending.queued, sizeof(io->output));
}

/**
 * @brief Copy a whole terminal write into the output queue, compacting if necessary.
 * @param[in,out] context Stable RuntimeIo slot supplied to the terminal.
 * @param[in] data Borrowed bytes outside the output buffer.
 * @param[in] size Number of bytes to append.
 * @return Nonzero on success, zero without appending if there is not enough space.
 */
int runtime_io_queue(void *context, const unsigned char *data, size_t size);

/**
 * @brief Measure input space before applying output pressure.
 * @param[in] io Borrowed connection buffers.
 * @return Maximum bytes for one read, or zero for a full buffer.
 */
size_t runtime_io_window(const RuntimeIo *io);

/**
 * @brief Ask Connection Core to plan a poll without consuming or queuing bytes.
 * @param[in] io Current input and output state.
 * @param[in] closing Nonzero to stop plain reads and drain pending writes.
 * @param[in] ssh_input_held Nonzero if SSH control processing defers input.
 * @param[in] zmodem Nonzero while a transfer owns input.
 * @return Teardown decision and plain socket interests for this snapshot.
 */
ConnectionPollPlan runtime_io_poll_plan(const RuntimeIo *io, int closing, int ssh_input_held,
                                        int zmodem);

/**
 * @brief Move any input suffix to the front and erase the vacated tail.
 * @param[in,out] io Connection buffers containing the consumed prefix.
 * @param[in] consumed Prefix length in bytes. Must not exceed io->used.
 */
void runtime_io_consume(RuntimeIo *io, size_t consumed);

/**
 * @brief Clear received bytes without changing output or terminal negotiation.
 * @param[in,out] io Connection buffers.
 * @return Nonzero if input was discarded, for the transfer quiet timer.
 */
int runtime_io_discard_input(RuntimeIo *io);

/**
 * @brief Erase queued and previously sent output through the high-water mark.
 * @param[in,out] io Connection buffers. Input and traffic counters are preserved.
 */
void runtime_io_discard_output(RuntimeIo *io);

/**
 * @brief Discard both directions on revocation.
 * @param[in,out] io Connection buffers. Traffic counters are preserved.
 */
void runtime_io_discard(RuntimeIo *io);

/**
 * @brief Clear both buffers and reset traffic counters for slot reuse.
 * @param[in,out] io Caller-owned slot. Its storage is not freed.
 */
void runtime_io_dispose(RuntimeIo *io);

/**
 * @brief Attempt a pending write before reading from a plain socket.
 * @param[in,out] io Connection buffers and traffic counters.
 * @param[in] fd Borrowed socket selected by the event loop.
 * @param[in] readable Nonzero for a read event with input space available.
 * @param[in] writable Nonzero for a write event with queued data.
 * @return Zero to disconnect. A retry without progress is not an error.
 *     The caller handles hangup after this exchange.
 */
int runtime_io_plain(RuntimeIo *io, RuntimeSocket fd, int readable, int writable);

/**
 * @brief Flush queued bytes and recheck output pressure before an SSH read.
 * @param[in,out] io Connection buffers and traffic counters.
 * @param[in,out] ssh Borrowed, ready SSH transport.
 * @param[in] input_held Nonzero to defer reads until pending controls are processed.
 * @return Zero to disconnect, nonzero to continue even if no bytes moved.
 *     The caller remains responsible for processing control messages.
 */
int runtime_io_ssh(RuntimeIo *io, LnSsh *ssh, int input_held);

#endif
