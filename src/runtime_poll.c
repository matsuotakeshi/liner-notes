#define _POSIX_C_SOURCE 200809L
#include "runtime_poll.h"
#include <stddef.h>

int runtime_poll_watch(RuntimePoll *batch, RuntimeSocket fd, short events, int slot) {
    if (batch->count >= RUNTIME_POLL_CAPACITY || slot < RUNTIME_POLL_LISTENER ||
        slot >= CONNECTION_MAX) {
        return 0;
    }
    unsigned index = batch->count++;
    batch->fds[index] = (RuntimePollFd){.fd = fd, .events = events};
    batch->slots[index] = slot;
    return 1;
}

int runtime_poll_begin(RuntimePoll *batch, RuntimeSocket listener) {
    batch->count = 0;
    batch->timeout_ms = 50;
    return runtime_poll_watch(batch, listener, POLLIN, RUNTIME_POLL_LISTENER);
}

int runtime_poll_wakeup(RuntimePoll *batch, int fd) {
    return fd < 0 || runtime_poll_watch(batch, (RuntimeSocket)fd, POLLIN, RUNTIME_POLL_WAKE);
}

RuntimePollStatus runtime_poll_wait(RuntimePoll *batch, RuntimeReady *ready) {
    *ready = (RuntimeReady){0};
#ifdef _WIN32
    int count = WSAPoll(batch->fds, batch->count, batch->timeout_ms);
#else
    int count = poll(batch->fds, batch->count, batch->timeout_ms);
#endif
    if (count < 0) {
        return runtime_socket_retryable() ? RUNTIME_POLL_RETRY : RUNTIME_POLL_FAILED;
    }
    ready->remaining = count;
    return RUNTIME_POLL_COMPLETE;
}

int runtime_poll_next(const RuntimePoll *batch, RuntimeReady *ready) {
    while (ready->next < batch->count && ready->remaining > 0) {
        unsigned index = ready->next++;
        short events = batch->fds[index].revents;
        if (!events) {
            continue;
        }
        /* A wakeup counts once even when several event bits are set. */
        ready->remaining--;
        int slot = batch->slots[index];
        if (slot >= 0) {
            ready->slot = slot;
            ready->events = events;
            return 1;
        }
        if (slot == RUNTIME_POLL_LISTENER) {
            ready->plain_ready = (events & POLLIN) ? &batch->fds[index] : NULL;
        } else if (slot == RUNTIME_POLL_SSH) {
            ready->ssh_ready = (events & POLLIN) ? &batch->fds[index] : NULL;
        }
    }
    return 0;
}
