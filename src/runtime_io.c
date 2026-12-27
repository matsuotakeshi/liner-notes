#define _POSIX_C_SOURCE 200809L
#include "runtime_io.h"
#include <limits.h>
#include <openssl/crypto.h>
#include <string.h>

_Static_assert(sizeof(((RuntimeIo *)0)->input) <= INT_MAX &&
                   sizeof(((RuntimeIo *)0)->output) <= INT_MAX,
               "socket transfer count must fit int");

int runtime_io_queue(void *context, const unsigned char *data, size_t size) {
    RuntimeIo *io = context;
    return connection_output_append(&io->pending, io->output, sizeof(io->output), data, size);
}

size_t runtime_io_window(const RuntimeIo *io) {
    return connection_receive_window(io->used, sizeof(io->input));
}

ConnectionPollPlan runtime_io_poll_plan(const RuntimeIo *io, int closing, int ssh_input_held,
                                          int zmodem) {
    ConnectionPollInput input = {.window = runtime_io_window(io),
                                 .queued = io->pending.queued,
                                 .output_capacity = sizeof(io->output),
                                 .closing = closing,
                                 .ssh_input_held = ssh_input_held,
                                 .zmodem = zmodem};
    return connection_poll_plan(input);
}

void runtime_io_consume(RuntimeIo *io, size_t consumed) {
    if (!consumed) {
        return;
    }
    io->used -= consumed;
    if (io->used) {
        memmove(io->input, io->input + consumed, io->used);
    }
    OPENSSL_cleanse(io->input + io->used, consumed);
}

int runtime_io_discard_input(RuntimeIo *io) {
    size_t bytes = io->used;
    runtime_io_consume(io, bytes);
    return bytes != 0;
}

void runtime_io_discard_output(RuntimeIo *io) {
    /* Include stale tails left by compaction, without touching unused MiB. */
    OPENSSL_cleanse(io->output, io->pending.highwater);
    io->pending = (ConnectionOutput){0};
}

void runtime_io_discard(RuntimeIo *io) {
    io->used = 0;
    runtime_io_discard_output(io);
    OPENSSL_cleanse(io->input, sizeof(io->input));
}

void runtime_io_dispose(RuntimeIo *io) {
    runtime_io_discard(io);
    io->rx_bytes = 0;
    io->tx_bytes = 0;
}

/* Both transports return zero for a retry. Only confirmed progress changes
 * the queue or byte counts. An SSH channel never uses the socket directly. */
static int write_pending(RuntimeIo *io, RuntimeSocket fd, LnSsh *ssh) {
    const unsigned char *data = io->output + io->pending.head;
    size_t size = io->pending.queued;
    int written = ssh ? ln_ssh_write(ssh, data, size) : runtime_socket_write(fd, data, size);
    if (written <= 0) {
        return written == 0;
    }
    if (!connection_output_consume(&io->pending, (size_t)written)) {
        return 0;
    }
    io->tx_bytes += (size_t)written;
    return 1;
}

static int read_available(RuntimeIo *io, RuntimeSocket fd, LnSsh *ssh, size_t size) {
    unsigned char *data = io->input + io->used;
    int received = ssh ? ln_ssh_read(ssh, data, size) : runtime_socket_read(fd, data, size);
    if (received < 0) {
        return 0;
    }
    io->used += (size_t)received;
    io->rx_bytes += (size_t)received;
    return 1;
}

int runtime_io_plain(RuntimeIo *io, RuntimeSocket fd, int readable, int writable) {
    if (writable && !write_pending(io, fd, NULL)) {
        return 0;
    }
    return !readable || read_available(io, fd, NULL, runtime_io_window(io));
}

int runtime_io_ssh(RuntimeIo *io, LnSsh *ssh, int input_held) {
    if (io->pending.queued && !write_pending(io, RUNTIME_SOCKET_INVALID, ssh)) {
        return 0;
    }
    if (input_held) {
        return 1;
    }
    size_t size =
        connection_read_budget(runtime_io_window(io), io->pending.queued, sizeof(io->output));
    return !size || read_available(io, RUNTIME_SOCKET_INVALID, ssh, size);
}
