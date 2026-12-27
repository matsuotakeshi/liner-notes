/* Use the real queue and erasure paths with deterministic short I/O.
 * No listener, SSH credentials or peer are required. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_io.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct LnSsh {
    int unused;
};
static LnSsh channel;
static RuntimeIo io;
static int send_result, receive_result;
static size_t sent_request, read_request;
static unsigned calls;
static const RuntimeSocket peer = 19;

static void prepare(int sent, int received) {
    send_result = sent;
    receive_result = received;
    calls = 0;
    read_request = sent_request = 0;
}

static int send_bytes(const void *data, size_t size) {
    assert(!calls && size && size == io.pending.queued);
    assert(data == io.output + io.pending.head);
    sent_request = size;
    calls++;
    return send_result;
}

static int receive_bytes(void *data, size_t size) {
    assert(calls == (sent_request ? 1u : 0u));
    assert(data == io.input + io.used && size && size <= sizeof(io.input) - io.used);
    if (receive_result > 0) {
        assert((size_t)receive_result <= size);
        memset(data, 0xff, (size_t)receive_result);
    }
    read_request = size;
    calls++;
    return receive_result;
}

int runtime_socket_write(RuntimeSocket fd, const unsigned char *data, size_t size) {
    assert(fd == peer);
    return send_bytes(data, size);
}

int runtime_socket_read(RuntimeSocket fd, unsigned char *data, size_t size) {
    assert(fd == peer);
    return receive_bytes(data, size);
}

int ln_ssh_write(LnSsh *ssh, const void *data, size_t size) {
    assert(ssh == &channel);
    return send_bytes(data, size);
}

int ln_ssh_read(LnSsh *ssh, void *data, size_t size) {
    assert(ssh == &channel);
    return receive_bytes(data, size);
}

static void plain_duplex(void) {
    const unsigned char data[] = {7, 0, 255, 3, 4, 5};
    assert(runtime_io_queue(&io, data, sizeof(data)));
    assert(!runtime_io_queue(&io, data, SIZE_MAX));
    prepare(2, 3);
    assert(runtime_io_plain(&io, peer, 1, 1));
    assert(calls == 2 && sent_request == sizeof(data) && read_request == 512);
    assert(io.tx_bytes == 2 && io.rx_bytes == 3 && io.used == 3);
    assert(io.pending.queued == 4 && !memcmp(io.output + io.pending.head, data + 2, 4));
    prepare(0, 0);
    assert(runtime_io_plain(&io, peer, 1, 1));
    assert(calls == 2 && io.tx_bytes == 2 && io.rx_bytes == 3 && io.pending.head == 2);
    prepare(-1, 1);
    assert(!runtime_io_plain(&io, peer, 1, 1));
    assert(calls == 1 && !read_request && io.pending.queued == 4);
    prepare(4, -1);
    assert(!runtime_io_plain(&io, peer, 1, 1));
    assert(calls == 2 && !io.pending.queued && !io.pending.head);
    assert(io.tx_bytes == 6 && io.rx_bytes == 3 && io.used == 3);
    /* A drained queue can still contain sensitive data. Do not touch its unused suffix. */
    io.output[6] = 89;
    runtime_io_discard_output(&io);
    assert(!io.pending.highwater && !memcmp(io.output, (unsigned char[6]){0}, 6));
    assert(io.output[6] == 89 && io.used == 3 && io.input[2] == 255);
    io.output[6] = 0;
    runtime_io_dispose(&io);
    assert(!io.rx_bytes && !io.tx_bytes && !io.used && !io.input[2]);
}

static void channel_pressure(void) {
    /* Begin two bytes above the threshold. The second write restores input
     * in that same pass, except when control traffic holds it back. */
    size_t half = sizeof(io.output) / 2;
    io.pending.queued = io.pending.highwater = half + 2;
    prepare(1, 3);
    assert(runtime_io_ssh(&io, &channel, 0));
    assert(calls == 1 && sent_request == half + 2 && !read_request);
    prepare(1, 3);
    assert(runtime_io_ssh(&io, &channel, 0));
    assert(calls == 2 && io.used == 3 && io.tx_bytes == 2 && io.rx_bytes == 3);
    prepare(1, 3);
    assert(runtime_io_ssh(&io, &channel, 1));
    assert(calls == 1 && sent_request == half && !read_request);
    prepare(-1, 0);
    assert(!runtime_io_ssh(&io, &channel, 0));
    assert(calls == 1 && io.pending.queued == half - 1 && io.tx_bytes == 3);
    runtime_io_discard(&io);
    assert(!io.used && !io.input[2] && !io.pending.queued && !io.pending.highwater);
    assert(io.rx_bytes == 3 && io.tx_bytes == 3);
    io.used = sizeof(io.input) - 1;
    prepare(0, 1);
    assert(runtime_io_ssh(&io, &channel, 0));
    assert(calls == 1 && read_request == 1 && io.rx_bytes == 4);
    assert(!runtime_io_window(&io));
    prepare(0, 0);
    assert(runtime_io_ssh(&io, &channel, 0));
    assert(!calls);
    runtime_io_dispose(&io);
}

static ConnectionPollPlan plan(int closing, int held, int zmodem) {
    ConnectionPollInput input = {.window = runtime_io_window(&io),
                                 .queued = io.pending.queued,
                                 .output_capacity = sizeof(io.output),
                                 .closing = closing,
                                 .ssh_input_held = held,
                                 .zmodem = zmodem};
    return connection_poll_plan(input);
}

static void poll_pressure(void) {
    size_t half = sizeof(io.output) / 2;
    io.used = sizeof(io.input) - 1;
    io.pending.queued = io.pending.highwater = half + 1;
    ConnectionPollPlan next = plan(0, 0, 0);
    assert(!next.drop && !next.plain_read && next.plain_write);
    assert(io.pending.queued == half + 1 && io.used == sizeof(io.input) - 1);

    /* Resume reads exactly at the output threshold, unless closing. */
    io.pending.queued = half;
    next = plan(0, 0, 0);
    assert(!next.drop && next.plain_read && next.plain_write);
    next = plan(1, 0, 0);
    assert(!next.drop && !next.plain_read && next.plain_write);
    io.used = sizeof(io.input);
    assert(plan(0, 0, 0).drop);
    assert(!plan(0, 1, 0).drop);
    assert(!plan(0, 0, 1).drop);
    runtime_io_discard_output(&io);
    assert(plan(1, 1, 1).drop);
    runtime_io_dispose(&io);
}

static void clear_suffix(void) {
    const unsigned char payload[] = {7, 0, 255, 9, 10, 99};
    memcpy(io.input, payload, sizeof(payload));
    io.used = sizeof(payload);
    runtime_io_consume(&io, 0);
    assert(io.used == sizeof(payload) && !memcmp(io.input, payload, io.used));
    runtime_io_consume(&io, 2);
    assert(io.used == 4 && !memcmp(io.input, payload + 2, io.used));
    assert(!io.input[4] && !io.input[5]);
    assert(runtime_io_discard_input(&io));
    assert(!runtime_io_discard_input(&io));
    assert(!io.used && !memcmp(io.input, (unsigned char[6]){0}, 6));

    /* Force compaction and verify both copies disappear at disconnect. */
    size_t end = sizeof(io.output);
    io.pending = (ConnectionOutput){.head = end - 2, .queued = 2, .highwater = end};
    memcpy(io.output + end - 2, payload + 2, 2);
    assert(runtime_io_queue(&io, payload, sizeof(payload)));
    assert(!io.pending.head && io.pending.queued == 8 && io.pending.highwater == end);
    assert(io.output[0] == 255 && io.output[end - 2] == 255);
    runtime_io_dispose(&io);
    assert(!io.output[0] && !io.output[7] && !io.output[end - 2] && !io.output[end - 1]);
}

int main(void) {
    plain_duplex();
    channel_pressure();
    poll_pressure();
    clear_suffix();
    puts("PASS: short I/O, retry, SSH input pressure, slot reuse and buffer erasure");
    return 0;
}
