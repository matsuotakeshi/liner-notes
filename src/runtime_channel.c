#define _POSIX_C_SOURCE 200809L
#include "runtime_channel.h"
#include "runtime_poll.h"
#include "runtime_stream.h"

RuntimeChannelStep runtime_channel_prepare(Connection *c, uint64_t now, int *timeout_ms) {
    if (!c->ssh) {
        return RUNTIME_CHANNEL_READY;
    }
    /* Exchange queued data under the previous hold. A read may itself queue
     * controls, so decide whether to consume application input only after pumping. */
    if (ln_ssh_ready(c->ssh) && !runtime_io_ssh(&c->io, c->ssh, c->ssh_input_held)) {
        return RUNTIME_CHANNEL_CLOSED;
    }
    LnSshPumpResult control = ln_ssh_pump(c->ssh, now);
    if (control == LN_SSH_CLOSED) {
        return RUNTIME_CHANNEL_CLOSED;
    }
    unsigned columns;
    unsigned rows;
    if (ln_ssh_dimensions(c->ssh, &columns, &rows)) {
        runtime_stream_dimensions(&c->app, c->door, columns, rows);
    }
    c->ssh_input_held = control == LN_SSH_MORE_MESSAGES;
    if (c->ssh_input_held) {
        *timeout_ms = 0;
    }
    if (!ln_ssh_ready(c->ssh)) {
        return RUNTIME_CHANNEL_WAIT;
    }
    return c->ssh_input_held ? RUNTIME_CHANNEL_HELD : RUNTIME_CHANNEL_READY;
}

short runtime_channel_interests(const Connection *c, ConnectionPollPlan plan) {
    if (c->ssh) {
        return ln_ssh_wants_write(c->ssh) ? POLLIN | POLLOUT : POLLIN;
    }
    return (plan.plain_read ? POLLIN : 0) | (plan.plain_write ? POLLOUT : 0);
}

int runtime_channel_dispatch(Connection *c, short events) {
    if (events & (POLLERR | POLLNVAL)) {
        return 0;
    }
    if (!c->ssh && !runtime_io_plain(&c->io, c->fd, events & POLLIN, events & POLLOUT)) {
        return 0;
    }
    return !(events & POLLHUP);
}
