/* Exercise the channel scheduler with a scripted control queue. The byte
 * buffers and libssh adapter have their own I/O and integration tests. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_channel.h"
#include "runtime_poll.h"
#include "runtime_stream.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct LnSsh {
    int ready;
    int ready_after;
    int wants_write;
    int resize;
    LnSshPumpResult result;
};

struct Door {
    int reserved;
};

static Connection peer;
static LnSsh channel;
static Door game;
static int reject;
static char calls[32];
static size_t used;

static void record(char code) {
    assert(used + 1 < sizeof(calls));
    calls[used++] = code;
    calls[used] = 0;
}

static void expect(const char *expected) {
    assert(!strcmp(expected, calls));
    used = 0;
    calls[0] = 0;
    assert(peer.fd == 7);
}

struct LnSshServer {
    int reserved;
};
static LnSshServer server;

static int authenticate(void *context, const char *user, const char *proof, int key) {
    (void)context;
    (void)user;
    (void)proof;
    (void)key;
    assert(0 && "authentication must wait for the channel pump");
    return 0;
}

LnSsh *ln_ssh_accept(LnSshServer *listener, int fd, uint64_t now, LnSshAuth auth, void *context) {
    assert(listener == &server && fd == 7 && now == 123);
    assert(auth == authenticate && context == &peer);
    record('a');
    return reject ? NULL : &channel;
}

int runtime_io_queue(void *context, const unsigned char *data, size_t size) {
    (void)context;
    (void)data;
    (void)size;
    assert(0 && "terminal_init stub must not send data");
    return 0;
}

int terminal_init(Terminal *t, TerminalMode mode, ByteSink write, void *context) {
    assert(t == &peer.terminal && write == runtime_io_queue && context == &peer.io);
    t->mode = mode;
    record('t');
    return !reject;
}

int terminal_charset_set(TerminalCharset *charset, TerminalEncoding encoding) {
    assert(charset == &peer.terminal.charset);
    record('c');
    return encoding == CHARSET_UTF8;
}

static void open_channels(void) {
    /* RAW bypasses text conversion. Telnet and SSH install the codec. */
    assert(runtime_channel_open(&peer, NULL, authenticate, 0, TERMINAL_RAW, CHARSET_UNSET));
    assert(!peer.ssh && peer.terminal.mode == TERMINAL_RAW);
    assert(peer.initial_encoding == CHARSET_UNSET);
    expect("t");
    assert(runtime_channel_open(&peer, NULL, authenticate, 0, TERMINAL_TELNET, CHARSET_UTF8));
    assert(!peer.ssh && peer.terminal.mode == TERMINAL_TELNET);
    assert(peer.initial_encoding == CHARSET_UTF8);
    expect("tc");

    peer.initial_encoding = CHARSET_CP932;
    reject = 1;
    assert(!runtime_channel_open(&peer, NULL, authenticate, 0, TERMINAL_TELNET, CHARSET_UTF8));
    expect("t");
    assert(!runtime_channel_open(&peer, &server, authenticate, 123, TERMINAL_RAW, CHARSET_UTF8));
    assert(!peer.ssh);
    expect("a");
    reject = 0;

    /* A later failure leaves the accepted SSH handle attached for teardown. */
    assert(!runtime_channel_open(&peer, &server, authenticate, 123, TERMINAL_RAW, CHARSET_UNSET));
    assert(peer.ssh == &channel && peer.terminal.mode == TERMINAL_PLAIN);
    assert(peer.initial_encoding == CHARSET_CP932);
    expect("atc");
    peer.ssh = NULL;
    assert(runtime_channel_open(&peer, &server, authenticate, 123, TERMINAL_TELNET, CHARSET_UTF8));
    assert(peer.ssh == &channel && peer.terminal.mode == TERMINAL_PLAIN);
    assert(peer.initial_encoding == CHARSET_UTF8);
    expect("atc");
    peer.ssh = NULL;
}

int ln_ssh_ready(const LnSsh *ssh) {
    assert(ssh == &channel);
    record('r');
    return ssh->ready;
}

int ln_ssh_wants_write(const LnSsh *ssh) {
    assert(ssh == &channel);
    return ssh->wants_write;
}

int runtime_io_plain(RuntimeIo *io, RuntimeSocket fd, int readable, int writable) {
    assert(io == &peer.io && fd == peer.fd);
    record('p');
    if (readable) {
        record('i');
    }
    if (writable) {
        record('o');
    }
    return !reject;
}

int runtime_io_ssh(RuntimeIo *io, LnSsh *ssh, int held) {
    assert(io == &peer.io && ssh == &channel);
    record(held ? 'h' : 'i');
    return !reject;
}

LnSshPumpResult ln_ssh_pump(LnSsh *ssh, uint64_t now) {
    assert(ssh == &channel && now == 123);
    record('c');
    ssh->ready = ssh->ready_after;
    return ssh->result;
}

int ln_ssh_dimensions(LnSsh *ssh, unsigned *columns, unsigned *rows) {
    assert(ssh == &channel);
    record('w');
    *columns = 80;
    *rows = 24;
    return ssh->resize;
}

void runtime_stream_dimensions(Session *s, Door *door, unsigned columns, unsigned rows) {
    assert(s == &peer.app && door == &game && columns == 80 && rows == 24);
    record('d');
}

static void plain(void) {
    int timeout = 19;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_READY);
    assert(timeout == 19);
    expect("");
    ConnectionPollPlan plan = {0};
    assert(!runtime_channel_interests(&peer, plan));
    plan.plain_read = 1;
    assert(runtime_channel_interests(&peer, plan) == POLLIN);
    plan.plain_write = 1;
    assert(runtime_channel_interests(&peer, plan) == (POLLIN | POLLOUT));
    assert(runtime_channel_dispatch(&peer, POLLOUT));
    expect("po");
    assert(!runtime_channel_dispatch(&peer, POLLIN | POLLOUT | POLLHUP));
    expect("pio");
    assert(!runtime_channel_dispatch(&peer, POLLIN | POLLERR));
    assert(!runtime_channel_dispatch(&peer, POLLOUT | POLLNVAL));
    expect("");
    reject = 1;
    assert(!runtime_channel_dispatch(&peer, POLLIN));
    expect("pi");
    reject = 0;
}

/* A hangup during SSH setup must not release application data or detach
 * the channel. The connection owner still has to dispose of it. */
static void closed_during_setup(void) {
    int timeout = 19;
    peer.ssh = &channel;
    channel.result = LN_SSH_CLOSED;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_CLOSED);
    assert(peer.ssh == &channel && timeout == 19);
    expect("rc");
    peer.ssh = NULL;
}

static void negotiate(void) {
    int timeout = 19;
    peer.ssh = &channel;
    ConnectionPollPlan plan = {0};
    assert(runtime_channel_interests(&peer, plan) == POLLIN);
    channel.wants_write = 1;
    assert(runtime_channel_interests(&peer, plan) == (POLLIN | POLLOUT));
    assert(runtime_channel_dispatch(&peer, POLLIN | POLLOUT));
    assert(!runtime_channel_dispatch(&peer, POLLIN | POLLHUP));
    expect("");

    channel.result = LN_SSH_MORE_MESSAGES;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_WAIT);
    assert(!timeout && peer.ssh_input_held);
    expect("rcwr");

    /* Setup completes during the pump. No data exchange preceded it. */
    timeout = 19;
    channel.ready_after = 1;
    channel.result = LN_SSH_DRAINED;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_READY);
    assert(timeout == 19 && !peer.ssh_input_held);
    expect("rcwr");
}

static void controls(void) {
    int timeout = 19;
    peer.door = &game;
    channel.resize = 1;
    channel.result = LN_SSH_MORE_MESSAGES;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_HELD);
    assert(!timeout && peer.ssh_input_held);
    expect("ricwdr");

    /* Keep writing but defer the read until after earlier controls. */
    timeout = 19;
    channel.resize = 0;
    channel.result = LN_SSH_DRAINED;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_READY);
    assert(timeout == 19 && !peer.ssh_input_held);
    expect("rhcwr");

    reject = 1;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_CLOSED);
    expect("ri");
    reject = 0;
    channel.result = LN_SSH_CLOSED;
    assert(runtime_channel_prepare(&peer, 123, &timeout) == RUNTIME_CHANNEL_CLOSED);
    expect("ric");
}

int main(void) {
    peer.fd = 7;
    open_channels();
    plain();
    closed_during_setup();
    negotiate();
    controls();
    puts("PASS runtime channel: poll order, SSH setup, holds, dimensions and shutdown");
    return 0;
}
