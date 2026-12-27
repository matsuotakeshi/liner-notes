#define _POSIX_C_SOURCE 200809L
#include "runtime_watch.h"
#include "runtime_channel.h"
#include "runtime_deadlines.h"
#include "runtime_door.h"
#include "runtime_interactive.h"
#include "runtime_queue.h"
#include "runtime_records.h"
#include "runtime_zmodem.h"
#include "zmodem_host.h"

/* The poll preparation loop owns teardown. Never release the slot here:
 * a failed step must skip both the idle check and the next log update. */
static int advance_application(Connection *c, uint64_t now, int allow_input,
                               RuntimeTransferLauncher *launcher) {
    if (c->app.connection.door) {
        return runtime_door_advance(c, now, allow_input);
    }
    if (c->app.connection.zmodem) {
        return runtime_zmodem_advance(c, now, allow_input, launcher, runtime_queue_route);
    }
    return runtime_interactive_advance(c, now, allow_input);
}

static int advance_connection(Connection *c, uint64_t now, int *timeout,
                              const ConnectionPolicy *policy, RuntimeTransferLauncher *launcher) {
    if (!runtime_check_session_time(c, policy, now)) {
        return 0;
    }
    RuntimeChannelStep step = runtime_channel_prepare(c, now, timeout);
    if (step == RUNTIME_CHANNEL_CLOSED) {
        return 0;
    }
    if (step != RUNTIME_CHANNEL_WAIT &&
        !advance_application(c, now, step == RUNTIME_CHANNEL_READY, launcher)) {
        return 0;
    }
    return runtime_check_idle_time(c, policy, now);
}

/* Only the cursor owner releases the slot. A journal or registration failure
 * stops preparation but leaves the already registered prefix intact. */
RuntimeWatch runtime_watch_session(RuntimePoll *poll, const ConnectionCursor *cursor, uint64_t now,
                                   const ConnectionPolicy *policy,
                                   RuntimeTransferLauncher *launcher) {
    Connection *c = cursor->current;
    Session *s = &c->app;
    if (!runtime_records_update(&s->core, now, RUNTIME_RECORDS_BEFORE)) {
        return RUNTIME_WATCH_FAILED;
    }
    if (!advance_connection(c, now, &poll->timeout_ms, policy, launcher)) {
        return RUNTIME_WATCH_DROP;
    }
    /* Login or logout may have changed the recorded identity in this pass. */
    if (!runtime_records_update(&s->core, now, RUNTIME_RECORDS_AFTER)) {
        return RUNTIME_WATCH_FAILED;
    }

    int zmodem = s->connection.zmodem;
    ConnectionPollPlan plan =
        runtime_io_poll_plan(&c->io, s->core.closing, c->ssh_input_held, zmodem);
    if (plan.drop) {
        return RUNTIME_WATCH_DROP;
    }
    if (zmodem && !runtime_poll_wakeup(poll, zhost_control_fd(c->transfer.host))) {
        return RUNTIME_WATCH_FAILED;
    }
    /* An earlier peer or SSH control may already require an immediate poll.
     * The input query only shortens the wait. Still register every socket. */
    if (poll->timeout_ms != 0) {
        int input_ready = runtime_interactive_buffered(c);
        poll->timeout_ms =
            connection_poll_timeout(poll->timeout_ms, zmodem, input_ready, s->core.wake, now);
    }
    if (!runtime_poll_watch(poll, c->fd, runtime_channel_interests(c, plan), cursor->slot)) {
        return RUNTIME_WATCH_FAILED;
    }
    return RUNTIME_WATCH_READY;
}
