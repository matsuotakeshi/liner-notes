/* Exercise the actual terminal decoder and queue. Only the two destinations
 * have synthetic capacity. No socket, SSH, helper or game process is used. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_stream.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Door {
    size_t room;
};
struct ZHost {
    size_t room;
};
static Connection peer;
static Door game;
static ZHost helper;
static unsigned char received[16];
static size_t count;
static int reject;

int door_room(Door *door) {
    assert(door == &game);
    return door->room > 0;
}

int zhost_room(ZHost *host) {
    assert(host == &helper);
    return host->room > 0;
}

static int accept_byte(size_t *room, unsigned char byte) {
    assert(*room && count < sizeof(received));
    if (reject) {
        return 0;
    }
    (*room)--;
    received[count++] = byte;
    return 1;
}

int door_input(Door *door, unsigned char byte) {
    return accept_byte(&door->room, byte);
}

int zhost_input(ZHost *host, unsigned char byte) {
    return accept_byte(&host->room, byte);
}

/* Stream processing must never reach the transports directly. */
int runtime_socket_write(RuntimeSocket fd, const unsigned char *data, size_t size) {
    (void)fd;
    (void)data;
    (void)size;
    abort();
}

int runtime_socket_read(RuntimeSocket fd, unsigned char *data, size_t size) {
    (void)fd;
    (void)data;
    (void)size;
    abort();
}

int ln_ssh_write(LnSsh *ssh, const void *data, size_t size) {
    (void)ssh;
    (void)data;
    (void)size;
    abort();
}

int ln_ssh_read(LnSsh *ssh, void *data, size_t size) {
    (void)ssh;
    (void)data;
    (void)size;
    abort();
}

static void load_input(const unsigned char *bytes, size_t size) {
    assert(!peer.io.used && size <= sizeof(peer.io.input));
    memcpy(peer.io.input, bytes, size);
    peer.io.used = size;
}

static void start(void) {
    Terminal *t = &peer.terminal;
    assert(terminal_init(t, TERMINAL_TELNET, runtime_io_queue, &peer.io));
    const unsigned char negotiate[] = {255, 253, 0, 255, 251, 0};
    for (size_t i = 0; i < sizeof(negotiate); i++) {
        assert(!terminal_receive(t, negotiate[i], 0));
    }
    assert(terminal_binary_ready(t));
    assert(!runtime_stream_prepare(&peer));
    peer.app.core.active = 1;
    peer.app.core.closing = 1;
    assert(!runtime_stream_prepare(&peer) && !t->binary);
    peer.app.core.closing = 0;
    assert(runtime_stream_prepare(&peer) && t->binary);
    runtime_io_discard_output(&peer.io);
    const unsigned char data[] = {29, 0, 255};
    const unsigned char wire[] = {29, 0, 255, 255};
    assert(runtime_stream_write(&peer, data, sizeof(data)));
    assert(peer.io.pending.queued == sizeof(wire));
    assert(!memcmp(peer.io.output, wire, sizeof(wire)));
}

static void door_bytes(void) {
    const unsigned char batch[] = {255, 251, 31,  255, 250, 31,  0,  29, 0,
                                   29,  255, 240, 'A', 255, 255, 29, 'X'};
    peer.door = &game;
    load_input(batch, sizeof(batch));
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_DOOR, 1, 1) == RUNTIME_STREAM_CONTINUE);
    assert(peer.io.used == sizeof(batch) && !terminal_window(&peer.terminal).columns);
    game.room = 1;
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_DOOR, 2, 0) == RUNTIME_STREAM_CONTINUE);
    assert(peer.io.used == sizeof(batch));
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_DOOR, 3, 1) == RUNTIME_STREAM_CONTINUE);
    assert(terminal_window(&peer.terminal).columns == 29);
    assert(count == 1 && received[0] == 'A' && peer.clock.last_input == 3);
    assert(peer.io.used == 4 && !memcmp(peer.io.input, batch + sizeof(batch) - 4, 4));

    game.room = 2;
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_DOOR, 4, 1) ==
           RUNTIME_STREAM_RETURN_TO_BBS);
    assert(count == 2 && received[1] == 255 && peer.clock.last_input == 4);
    assert(peer.io.used == 1 && *peer.io.input == 'X');
    runtime_stream_discard_typeahead(&peer);
    assert(!peer.io.used && !*peer.io.input && peer.io.pending.queued);
    assert(terminal_binary_ready(&peer.terminal));
    load_input(batch + sizeof(batch) - 1, 1);
    reject = 1;
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_DOOR, 5, 1) ==
           RUNTIME_STREAM_RETURN_TO_BBS);
    assert(!peer.io.used && count == 2);
    reject = 0;
    peer.door = NULL;
}

static void transfer_bytes(void) {
    const unsigned char bytes[] = {29, 0, 255, 255};
    peer.transfer.host = &helper;
    count = 0;
    helper.room = 3;
    load_input(bytes, 3);
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_TRANSFER, 6, 1) == RUNTIME_STREAM_CONTINUE);
    assert(!peer.io.used && count == 2);
    load_input(bytes + 3, 1);
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_TRANSFER, 7, 1) == RUNTIME_STREAM_CONTINUE);
    assert(!peer.io.used && count == 3 && !memcmp(received, bytes, 3));
    assert(peer.clock.last_input == 5);
    load_input(bytes, sizeof(bytes));
    helper.room = 1;
    reject = 1;
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_TRANSFER, 8, 1) ==
           RUNTIME_STREAM_DISCONNECT);
    assert(peer.io.used == sizeof(bytes) && count == 3);
    runtime_stream_discard_typeahead(&peer);
    const unsigned char disable[] = {255, 252, 0};
    load_input(disable, sizeof(disable));
    assert(runtime_stream_forward(&peer, RUNTIME_STREAM_TRANSFER, 9, 1) ==
           RUNTIME_STREAM_DISCONNECT);
    assert(peer.io.used == sizeof(disable) && !terminal_binary_ready(&peer.terminal));
}

int main(void) {
    start();
    door_bytes();
    transfer_bytes();
    terminal_dispose(&peer.terminal);
    runtime_io_dispose(&peer.io);
    puts("PASS runtime streams: flow control, NAWS, split IAC, escape and failed delivery");
    return 0;
}
