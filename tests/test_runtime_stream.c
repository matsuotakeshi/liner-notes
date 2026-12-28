/* Exercise the actual terminal decoder and queue. Only the two destinations
 * have synthetic capacity. No socket, SSH, helper or game process is used. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_stream.h"
#include "terminal_pager.h"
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

static unsigned changes, resizes;
static TerminalDimensions last_size;

void session_dimensions(Session *session, unsigned columns, unsigned rows) {
    TerminalDimensions size = terminal_dimensions(columns, rows);
    changes++;
    session->connection.columns = size.columns;
    session->connection.rows = size.rows;
}

int door_resize(Door *door, unsigned columns, unsigned rows) {
    assert(door == &game);
    resizes++;
    last_size = (TerminalDimensions){columns, rows};
    return 0; /* A vanished PTY is handled by the pump. */
}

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

/* Keep a member override until the first complete window arrives. A raw
 * change on either axis is sufficient. Final input cannot resize a stopped PTY. */
static void dimensions(void) {
    Terminal *t = &peer.terminal;
    TerminalWindow before = terminal_window(t);
    peer.app.connection.columns = 90;
    peer.app.connection.rows = 28;
    runtime_stream_naws(&peer, &game, before);
    assert(!changes && !resizes && peer.app.connection.columns == 90);

    const unsigned char resize[] = {255, 251, 31, 255, 250, 31, 0, 100, 0, 0, 255, 240};
    for (size_t i = 0; i < sizeof(resize); i++) {
        unsigned char byte;
        assert(!terminal_binary_receive(t, resize[i], &byte));
        assert(!changes && !resizes);
        runtime_stream_naws(&peer, &game, before);
    }
    assert(changes == 1 && resizes == 1 && last_size.columns == 100 && last_size.rows == 24);
    before = terminal_window(t);
    runtime_stream_naws(&peer, &game, before);
    assert(changes == 1 && resizes == 1);
    t->telnet.height = 40;
    runtime_stream_naws(&peer, NULL, before);
    assert(changes == 2 && resizes == 1 && peer.app.connection.rows == 40);
    before = terminal_window(t);
    t->telnet.width = 120;
    runtime_stream_naws(&peer, &game, before);
    assert(changes == 3 && resizes == 2 && last_size.columns == 120 && last_size.rows == 40);
    runtime_stream_dimensions(&peer.app, &game, 65535, 30);
    assert(changes == 4 && resizes == 3 && last_size.columns == 80 && last_size.rows == 30);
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

void test_runtime_interactive(Connection *c);

int main(void) {
    start();
    dimensions();
    terminal_dispose(&peer.terminal);
    runtime_io_dispose(&peer.io);
    peer.app.core.active = 0;
    start();
    door_bytes();
    transfer_bytes();
    terminal_dispose(&peer.terminal);
    runtime_io_dispose(&peer.io);
    memset(&peer, 0, sizeof(peer));
    test_runtime_interactive(&peer);
    puts("PASS runtime streams: flow control, NAWS, split IAC, escape and failed delivery");
    return 0;
}
