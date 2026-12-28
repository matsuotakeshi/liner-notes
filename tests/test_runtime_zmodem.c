/* Keep the binary pump independent of the worker queue and terminal transport. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_zmodem.h"
#include "runtime_stream.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct ZHost {
    int submitted;
};

static Connection client;
static ZHost helper;
static RuntimeTransferLauncher launcher;
static RuntimeTransferStep launch, pump;
static RuntimeZmodemRoute route;
static int prepared, binary, pending, drained, forwarded;
static char trace[32];
static size_t used;

static void record(char event) {
    assert(used + 1 < sizeof(trace));
    trace[used++] = event;
    trace[used] = 0;
}

int runtime_stream_prepare(Connection *c) {
    assert(c == &client);
    record('P');
    return prepared;
}

int terminal_binary_ready(const Terminal *t) {
    assert(t == &client.terminal);
    record('B');
    return binary;
}

int runtime_io_discard_input(RuntimeIo *io) {
    assert(io == &client.io);
    record('D');
    int had_input = io->used != 0;
    io->used = 0;
    return had_input;
}

int runtime_transfer_drain(RuntimeTransfer *transfer, Session *s, Terminal *t, uint64_t now,
                           int discarded) {
    assert(transfer == &client.transfer && s == &client.app && t == &client.terminal);
    assert(!client.io.used && now == 123);
    record(discarded ? 'X' : 'Q');
    return drained;
}

RuntimeTransferStep runtime_transfer_ensure(RuntimeTransfer *transfer, const Session *s,
                                            RuntimeTransferLauncher *start, uint64_t now) {
    assert(transfer == &client.transfer && s == &client.app && start == &launcher && now == 123);
    record('L');
    return launch;
}

int runtime_stream_write(void *context, const unsigned char *bytes, size_t size) {
    (void)context;
    (void)bytes;
    (void)size;
    assert(0);
    return 0;
}

RuntimeTransferStep runtime_transfer_pump(RuntimeTransfer *transfer, const Session *s,
                                          ByteSink write, void *context, uint64_t now) {
    assert(transfer == &client.transfer && s == &client.app && now == 123);
    assert(write == runtime_stream_write && context == &client);
    record('O');
    return pump;
}

const char *zhost_request(ZHost *host) {
    assert(host == &helper);
    record('H');
    return pending ? "control" : NULL;
}

static RuntimeZmodemRoute request(const Session *s, int generation, const char *line) {
    assert(s == &client.app && generation == 73 && !strcmp(line, "control"));
    record('R');
    return route;
}

void zhost_submitted(ZHost *host) {
    assert(host == &helper && pending);
    record('A');
    host->submitted++;
    pending = 0;
}

RuntimeStreamResult runtime_stream_forward(Connection *c, RuntimeStreamTarget target, uint64_t now,
                                           int allow_input) {
    assert(c == &client && target == RUNTIME_STREAM_TRANSFER && now == 123);
    record(allow_input ? 'F' : 'W');
    return forwarded ? RUNTIME_STREAM_CONTINUE : RUNTIME_STREAM_DISCONNECT;
}

static void step(int input, int keep, const char *expected) {
    used = 0;
    assert(runtime_zmodem_advance(&client, 123, input, &launcher, request) == keep);
    assert(!strcmp(trace, expected));
}

static void startup_and_drain(void) {
    step(1, 0, "P");
    prepared = 1;
    step(1, 0, "PB");
    binary = 1;
    client.io.used = 3;
    launch = RUNTIME_TRANSFER_DISCONNECT;
    step(1, 0, "PBL");
    launch = RUNTIME_TRANSFER_DRAINING;
    step(1, 1, "PBL");
    assert(client.io.used == 3);
    client.transfer.drain.finished = 1;
    drained = 1;
    step(1, 1, "PBDX");
    drained = 0;
    step(0, 0, "PBDQ");
    client.transfer.drain.finished = 0;

    launch = RUNTIME_TRANSFER_READY;
    client.io.used = 2;
    pump = RUNTIME_TRANSFER_DISCONNECT;
    step(1, 0, "PBLO");
    pump = RUNTIME_TRANSFER_DRAINING;
    step(1, 1, "PBLOD");
    assert(!client.io.used);
}

static void control_under_pressure(void) {
    pump = RUNTIME_TRANSFER_READY;
    forwarded = 1;
    pending = 1;
    route = RUNTIME_ZMODEM_REJECTED;
    step(1, 0, "PBLOHR");
    assert(pending && !helper.submitted);
    route = RUNTIME_ZMODEM_BUSY;
    client.io.pending.queued = sizeof(client.io.output) / 2 + 1;
    step(1, 1, "PBLHRF");
    assert(pending && !helper.submitted);
    route = RUNTIME_ZMODEM_QUEUED;
    client.io.pending.queued--;
    step(0, 1, "PBLOHRAW");
    assert(!pending && helper.submitted == 1);
    forwarded = 0;
    step(1, 0, "PBLOHF");
    assert(helper.submitted == 1);
}

int main(void) {
    client.transfer.generation = 73;
    client.transfer.host = &helper;
    startup_and_drain();
    control_under_pressure();
    puts("PASS runtime ZMODEM: launch, drain, backpressure and control acknowledgement");
    return 0;
}
