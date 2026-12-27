#define _POSIX_C_SOURCE 200809L
#include "runtime_channel.h"
#include "runtime_poll.h"
#include "runtime_stream.h"
#include <stdio.h>

int runtime_channel_open(Connection *c, LnSshServer *ssh, LnSshAuth authenticate, uint64_t now,
                         TerminalMode mode, TerminalEncoding encoding) {
    if (ssh) {
        c->ssh = ln_ssh_accept(ssh, (int)c->fd, now, authenticate, c);
        if (!c->ssh) {
            return 0;
        }
    }
    if (!terminal_init(&c->terminal, ssh ? TERMINAL_PLAIN : mode, runtime_io_queue, &c->io)) {
        return 0;
    }
    if (c->terminal.mode != TERMINAL_RAW && !terminal_charset_set(&c->terminal.charset, encoding)) {
        fprintf(stderr, "terminal charset unavailable for new connection\n");
        return 0;
    }
    c->initial_encoding = encoding;
    return 1;
}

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
