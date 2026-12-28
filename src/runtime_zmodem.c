#define _POSIX_C_SOURCE 200809L
#include "runtime_zmodem.h"
#include "runtime_stream.h"

/* A busy worker leaves the line pending without blocking binary input. */
static int route_control(const Session *session, RuntimeTransfer *transfer,
                         RuntimeZmodemRequest request) {
    const char *line = zhost_request(transfer->host);
    if (!line) {
        return 1;
    }
    switch (request(session, transfer->generation, line)) {
    case RUNTIME_ZMODEM_QUEUED:
        zhost_submitted(transfer->host);
        return 1;
    case RUNTIME_ZMODEM_BUSY:
        return 1;
    case RUNTIME_ZMODEM_REJECTED:
        return 0;
    }
    return 0;
}

int runtime_zmodem_advance(Connection *c, uint64_t now, int allow_input,
                           RuntimeTransferLauncher *launcher, RuntimeZmodemRequest request) {
    /* The helper and zhost watchdog enforce inactivity, not total receive time. */
    if (!runtime_stream_prepare(c) || !terminal_binary_ready(&c->terminal)) {
        return 0;
    }
    RuntimeTransfer *transfer = &c->transfer;
    if (transfer->drain.finished) {
        int discarded = runtime_io_discard_input(&c->io);
        return runtime_transfer_drain(transfer, &c->app, &c->terminal, now, discarded);
    }
    RuntimeTransferStep step = runtime_transfer_ensure(transfer, &c->app, launcher, now);
    if (step != RUNTIME_TRANSFER_READY) {
        /* Failed launch: begin discarding on the next pass. */
        return step == RUNTIME_TRANSFER_DRAINING;
    }
    if (runtime_io_output_ready(&c->io)) {
        step = runtime_transfer_pump(transfer, &c->app, runtime_stream_write, c, now);
        if (step == RUNTIME_TRANSFER_DISCONNECT) {
            return 0;
        }
        if (step == RUNTIME_TRANSFER_DRAINING) {
            runtime_io_discard_input(&c->io);
            return 1;
        }
    }
    if (!route_control(&c->app, transfer, request)) {
        return 0;
    }
    return runtime_stream_forward(c, RUNTIME_STREAM_TRANSFER, now, allow_input) !=
           RUNTIME_STREAM_DISCONNECT;
}
