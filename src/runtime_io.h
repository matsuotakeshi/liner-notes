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
    uint64_t rx_bytes, tx_bytes;
    size_t used;
    ConnectionOutput pending;
    unsigned char input[INPUT_LINE_MAX + 4096];
    unsigned char output[CONTENT_DISPLAY * 2];
} RuntimeIo;

/** Use the same producer threshold for UI output, Door and transfer pumps. */
static inline int runtime_io_output_ready(const RuntimeIo *io) {
    return connection_output_ready(io->pending.queued, sizeof(io->output));
}

/** Terminal sink. Context is a RuntimeIo. Copy all bytes or none.
 * @return Zero if there is insufficient room, nonzero on success.
 */
int runtime_io_queue(void *context, const unsigned char *data, size_t size);

/** Input space for one read before applying output pressure. */
size_t runtime_io_window(const RuntimeIo *io);

/** Ask Connection Core to plan a poll from one buffer snapshot. A full input
 * buffer is distinct from a read paused by output pressure. Do not consume
 * input or change the output queue.
 */
ConnectionPollPlan runtime_io_poll_plan(const RuntimeIo *io, int closing, int ssh_input_held,
                                          int zmodem);

/** Consume at most io->used bytes. Erase the vacated tail after moving any suffix. */
void runtime_io_consume(RuntimeIo *io, size_t consumed);

/**
 * Drop all received bytes without disturbing output or terminal negotiation.
 * @return Nonzero if any input was discarded, for the transfer quiet timer.
 */
int runtime_io_discard_input(RuntimeIo *io);

/** Erase output including previously sent bytes, retaining input and counters. */
void runtime_io_discard_output(RuntimeIo *io);

/** Discard both directions on revocation. Keep traffic totals for this connection. */
void runtime_io_discard(RuntimeIo *io);

/** Release the buffers for slot reuse. Also reset traffic totals. */
void runtime_io_dispose(RuntimeIo *io);

/** Flush before reading according to the plain socket's poll interests.
 * @return Zero to disconnect. The caller handles hangup after this exchange.
 */
int runtime_io_plain(RuntimeIo *io, RuntimeSocket fd, int readable, int writable);

/** Exchange data on a borrowed ready SSH channel. Recheck pressure after writing.
 * @param input_held Nonzero while preceding control requests still need processing.
 * @return Zero to disconnect. No control messages are handled here.
 */
int runtime_io_ssh(RuntimeIo *io, LnSsh *ssh, int input_held);

#endif
