#define _POSIX_C_SOURCE 200809L
#include "runtime_poll.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#include <signal.h>
#endif

/* Inject native flags without waiting on real descriptors or relying on
 * a particular kernel's scheduling of simultaneous connection requests. */
static void add_event(RuntimePoll *batch, int slot, short events) {
    unsigned index = batch->count;
    RuntimeSocket fd = (RuntimeSocket)(index + 1);
    assert(runtime_poll_watch(batch, fd, POLLIN, slot));
    assert(batch->fds[index].fd == fd);
    assert(batch->fds[index].events == POLLIN);
    assert(batch->fds[index].revents == 0);
    batch->fds[index].revents = events;
}

static void mixed_events(void) {
    RuntimePoll batch = {0};
    add_event(&batch, RUNTIME_POLL_LISTENER, POLLIN);
    add_event(&batch, RUNTIME_POLL_SSH, POLLIN | POLLERR);
    add_event(&batch, RUNTIME_POLL_WAKE, POLLIN);
    add_event(&batch, 0, 0);
    add_event(&batch, 3, POLLOUT | POLLHUP);
    add_event(&batch, RUNTIME_POLL_WAKE, POLLERR);
    add_event(&batch, 5, POLLIN | POLLOUT);
    RuntimeReady ready = {.remaining = 6};
    assert(runtime_poll_next(&batch, &ready));
    assert(ready.slot == 3 && ready.events == (POLLOUT | POLLHUP));
    assert(ready.remaining == 2);
    assert(runtime_poll_next(&batch, &ready));
    assert(ready.slot == 5 && ready.events == (POLLIN | POLLOUT));
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.remaining == 0 && ready.plain_ready && ready.ssh_ready);

    batch.count = 0;
    add_event(&batch, RUNTIME_POLL_LISTENER, POLLERR);
    add_event(&batch, RUNTIME_POLL_SSH, POLLHUP);
    add_event(&batch, 1, 0);
    ready = (RuntimeReady){.remaining = 2};
    assert(!runtime_poll_next(&batch, &ready));
    assert(!ready.plain_ready && !ready.ssh_ready);
    assert(ready.next == 2 && ready.remaining == 0);
    ready = (RuntimeReady){0};
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.next == 0);
}

/* The cursor can stop between listeners. A wakeup uses one count and a
 * descriptor numbered zero must not be mistaken for an absent listener. */
static void interleaved_listeners(void) {
    RuntimePoll batch = {0};
    add_event(&batch, RUNTIME_POLL_SSH, POLLIN);
    add_event(&batch, 4, POLLOUT);
    add_event(&batch, RUNTIME_POLL_WAKE, POLLIN);
    assert(runtime_poll_watch(&batch, 0, POLLIN, RUNTIME_POLL_LISTENER));
    batch.fds[3].revents = POLLIN | POLLHUP;

    RuntimeReady ready = {.remaining = 4};
    assert(runtime_poll_next(&batch, &ready) && ready.slot == 4);
    assert(ready.ssh_ready && !ready.plain_ready && ready.remaining == 2);
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.ssh_ready && ready.plain_ready && ready.remaining == 0);
    assert(ready.ssh_ready == &batch.fds[0] && ready.ssh_ready->fd == 1);
    assert(ready.plain_ready == &batch.fds[3] && ready.plain_ready->fd == 0);

    /* Even a leftover event bit beyond the reported count is ignored. */
    ready = (RuntimeReady){.remaining = 3};
    assert(runtime_poll_next(&batch, &ready) && ready.slot == 4);
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.ssh_ready && !ready.plain_ready && ready.next == 3);
}

static void shorter_pass(void) {
    RuntimePoll batch = {0};
    add_event(&batch, RUNTIME_POLL_LISTENER, POLLIN);
    add_event(&batch, RUNTIME_POLL_SSH, POLLIN);
    add_event(&batch, RUNTIME_POLL_WAKE, POLLERR);
    add_event(&batch, 7, POLLHUP);
    RuntimeReady ready = {.remaining = 4};
    assert(runtime_poll_next(&batch, &ready) && ready.slot == 7);
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.plain_ready && ready.ssh_ready && ready.remaining == 0);

    /* Rebuild a shorter batch without an SSH listener. No old flags survive. */
    assert(runtime_poll_begin(&batch, 8));
    assert(runtime_poll_wakeup(&batch, -1));
    assert(batch.count == 1);
    assert(runtime_poll_wakeup(&batch, 0));
    add_event(&batch, 2, POLLIN);
    assert(batch.count == 3 && batch.timeout_ms == 50);
    assert(batch.fds[0].fd == 8 && batch.slots[0] == RUNTIME_POLL_LISTENER);
    assert(batch.fds[1].fd == 0 && batch.slots[1] == RUNTIME_POLL_WAKE);
    for (unsigned i = 0; i < 2; ++i) {
        assert(batch.fds[i].events == POLLIN && !batch.fds[i].revents);
    }
    ready = (RuntimeReady){.remaining = 1};
    assert(runtime_poll_next(&batch, &ready) && ready.slot == 2);
    assert(ready.events == POLLIN && ready.remaining == 0);
    assert(!runtime_poll_next(&batch, &ready));
    assert(!ready.plain_ready && !ready.ssh_ready);
}

static void capacity(void) {
    RuntimePoll batch = {0};
    assert(!runtime_poll_watch(&batch, 1, POLLIN, CONNECTION_MAX));
    assert(!runtime_poll_watch(&batch, 1, POLLIN, RUNTIME_POLL_LISTENER - 1));
    assert(!batch.count);
    add_event(&batch, RUNTIME_POLL_LISTENER, POLLIN);
    add_event(&batch, RUNTIME_POLL_SSH, POLLIN);
    add_event(&batch, RUNTIME_POLL_WAKE, POLLIN);
    for (int slot = 0; slot < CONNECTION_MAX; slot++) {
        if (slot < ZMODEM_MAX) {
            add_event(&batch, RUNTIME_POLL_WAKE, POLLIN);
        }
        add_event(&batch, slot, POLLIN);
    }
    assert(batch.count == RUNTIME_POLL_CAPACITY);
    assert(!runtime_poll_watch(&batch, 1, POLLIN, 0));
    assert(runtime_poll_wakeup(&batch, -2));
    assert(!runtime_poll_wakeup(&batch, 0));
    assert(batch.count == RUNTIME_POLL_CAPACITY);
    RuntimeReady ready = {.remaining = RUNTIME_POLL_CAPACITY};
    for (int slot = 0; slot < CONNECTION_MAX; slot++) {
        assert(runtime_poll_next(&batch, &ready));
        assert(ready.slot == slot && ready.events == POLLIN);
    }
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.remaining == 0 && ready.plain_ready && ready.ssh_ready);
}

static void endpoint_contract(void) {
    assert(runtime_socket_startup());
    struct sockaddr_in endpoint;
    assert(runtime_socket_endpoint("127.0.0.1", 0, NULL));
    assert(!runtime_socket_endpoint("localhost", 1, NULL));
    assert(runtime_socket_endpoint("127.0.0.1", 65535, &endpoint));
    assert(!runtime_socket_endpoint("127.0.0.256", 1, &endpoint));
    assert(endpoint.sin_family == AF_INET && ntohs(endpoint.sin_port) == 65535);

    char label[32];
    runtime_socket_format_peer(&endpoint, label, sizeof(label));
    assert(strcmp(label, "127.0.0.1:65535") == 0);
    char short_label[] = ".....";
    runtime_socket_format_peer(&endpoint, short_label, 4);
    assert(strcmp(short_label, "127") == 0 && short_label[4] == '.');
    assert(runtime_socket_cleanup());
}

/* Exercise the native wait as well as the injected event combinations. */
static void listener_wait(void) {
    assert(runtime_socket_startup());
#ifndef _WIN32
    struct sigaction action;
    assert(!sigaction(SIGPIPE, NULL, &action) && action.sa_handler == SIG_IGN);
#endif
    const char *address = "127.0.0.1";
    struct sockaddr_in addr;
    RuntimeSocket listener;
    unsigned port;
    assert(runtime_socket_endpoint(address, 0, &addr));
    assert(!runtime_socket_listen(addr, address, 1, &listener, &port));
    RuntimePoll batch;
    assert(runtime_poll_begin(&batch, listener));
    batch.timeout_ms = 0;
    RuntimeReady ready;
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    assert(!ready.remaining && !ready.next);
    struct sockaddr_in unused;
    assert(runtime_socket_accept(listener, &unused) == RUNTIME_SOCKET_INVALID);
    assert(runtime_socket_retryable());

    RuntimeSocket client = socket(AF_INET, SOCK_STREAM, 0);
    assert(client != RUNTIME_SOCKET_INVALID);
    assert(runtime_socket_endpoint(address, (unsigned short)port, &addr));
    assert(!connect(client, (struct sockaddr *)&addr, sizeof(addr)));
    batch.timeout_ms = 2000;
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    assert(ready.remaining == 1 && !ready.next);
    assert(!runtime_poll_next(&batch, &ready));
    assert(ready.plain_ready && ready.plain_ready->fd == listener && !ready.ssh_ready);
    RuntimeSocket accepted = runtime_socket_accept(listener, &addr);
    assert(accepted != RUNTIME_SOCKET_INVALID);
    batch.timeout_ms = 0;
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    assert(!ready.remaining && !ready.next && !ready.plain_ready && !ready.ssh_ready);
    assert(!batch.fds[0].revents);

    /* Test an empty nonblocking read, one readable byte, then EOF. */
    assert(runtime_socket_prepare_peer(accepted));
    unsigned char byte = 0;
    assert(runtime_socket_read(accepted, &byte, 1) == 0);
    assert(runtime_poll_watch(&batch, accepted, POLLIN, 0));
    /* A later registration failure must leave the prefix usable by native poll. */
    assert(!runtime_poll_watch(&batch, client, POLLOUT, CONNECTION_MAX));
    assert(batch.count == 2);
    batch.timeout_ms = 2000;
    assert(runtime_socket_write(client, (const unsigned char *)"X", 1) == 1);
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    assert(runtime_poll_next(&batch, &ready) && ready.slot == 0 && (ready.events & POLLIN));
    assert(!runtime_poll_next(&batch, &ready) && !ready.remaining);
    assert(runtime_socket_read(accepted, &byte, 1) == 1 && byte == 'X');
    runtime_socket_close(client);
    assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
    assert(runtime_poll_next(&batch, &ready) && ready.slot == 0);
    assert(runtime_socket_read(accepted, &byte, 1) == -1);
    runtime_socket_close(accepted);
    runtime_socket_close(listener);
    assert(runtime_socket_cleanup());
}

/* Two real listening sockets, no SSH handshake. A ready descriptor must
 * retain its role when the next pass accepts on the other port. */
static void paired_listeners(void) {
    const char *address = "127.0.0.1";
    assert(runtime_socket_startup());
    struct sockaddr_in addr;
    assert(runtime_socket_endpoint(address, 0, &addr));
    RuntimeSocket listener[2];
    unsigned port[2];
    for (int i = 0; i < 2; i++) {
        assert(!runtime_socket_listen(addr, address, 1, &listener[i], &port[i]));
    }
    RuntimePoll batch;
    RuntimeReady ready;
    for (int i = 1; i >= 0; i--) {
        assert(runtime_poll_begin(&batch, listener[0]));
        assert(runtime_poll_watch(&batch, listener[1], POLLIN, RUNTIME_POLL_SSH));
        RuntimeSocket client = socket(AF_INET, SOCK_STREAM, 0);
        assert(client != RUNTIME_SOCKET_INVALID);
        assert(runtime_socket_endpoint(address, (unsigned short)port[i], &addr));
        assert(!connect(client, (struct sockaddr *)&addr, sizeof(addr)));
        batch.timeout_ms = 2000;
        assert(runtime_poll_wait(&batch, &ready) == RUNTIME_POLL_COMPLETE);
        assert(ready.remaining == 1 && !runtime_poll_next(&batch, &ready));
        if (i) {
            assert(!ready.plain_ready && ready.ssh_ready && ready.ssh_ready->fd == listener[i]);
        } else {
            assert(!ready.ssh_ready && ready.plain_ready && ready.plain_ready->fd == listener[i]);
        }
        RuntimeSocket accepted = runtime_socket_accept(listener[i], &addr);
        assert(accepted != RUNTIME_SOCKET_INVALID);
        runtime_socket_close(accepted);
        runtime_socket_close(client);
    }
    runtime_socket_close(listener[1]);
    runtime_socket_close(listener[0]);
    assert(runtime_socket_cleanup());
}

int main(void) {
    mixed_events();
    interleaved_listeners();
    shorter_pass();
    capacity();
    endpoint_contract();
    listener_wait();
    paired_listeners();
    puts("PASS: poll wakeups, listener readiness, slot order and bounded descriptor reuse");
    return 0;
}
