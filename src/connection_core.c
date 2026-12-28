#include "connection_core.h"
#include <stdio.h>
#include <string.h>

uint64_t connection_elapsed(uint64_t now, uint64_t since) {
    return now >= since ? now - since : 0;
}

int connection_output_append(ConnectionOutput *queue, unsigned char *buffer, size_t capacity,
                             const unsigned char *data, size_t size) {
    if (size > capacity - queue->queued) {
        return 0;
    }
    if (queue->head > capacity - queue->queued - size) {
        memmove(buffer, buffer + queue->head, queue->queued);
        queue->head = 0;
    }
    if (size) {
        memcpy(buffer + queue->head + queue->queued, data, size);
        queue->queued += size;
    }
    size_t end = queue->head + queue->queued;
    if (end > queue->highwater) {
        queue->highwater = end;
    }
    return 1;
}

int connection_output_consume(ConnectionOutput *queue, size_t size) {
    if (size > queue->queued) {
        return 0;
    }
    queue->queued -= size;
    queue->head = queue->queued ? queue->head + size : 0;
    return 1;
}

size_t connection_receive_window(size_t used, size_t capacity) {
    size_t room = used < capacity ? capacity - used : 0;
    return room < 512 ? room : 512;
}

ConnectionPollPlan connection_poll_plan(ConnectionPollInput input) {
    int drained = input.closing && !input.queued;
    int input_stalled = !input.window && !input.ssh_input_held && !input.zmodem;
    if (drained || input_stalled) {
        return (ConnectionPollPlan){.drop = 1};
    }
    size_t budget = connection_read_budget(input.window, input.queued, input.output_capacity);
    return (ConnectionPollPlan){.plain_read = !input.closing && budget,
                                .plain_write = input.queued != 0};
}

int connection_poll_timeout(int budget, int zmodem, int input_ready, uint64_t wake, uint64_t now) {
    if (input_ready || budget <= 0) {
        return 0;
    }
    if (zmodem) {
        return 1;
    }
    /* This slot already advanced. Only future timers shorten the next poll. */
    uint64_t delay = wake > now ? wake - now : 0;
    return delay && delay < (uint64_t)budget ? (int)delay : budget;
}

void connection_transfer_end(ConnectionTransferDrain *drain, uint64_t now) {
    drain->finished = now;
    drain->quiet_since = now;
}

TransferDrainDecision connection_transfer_step(ConnectionTransferDrain *drain, uint64_t now,
                                               int discarded) {
    enum { QUIET_MS = 500, DRAIN_MS = 2000 };
    if (discarded) {
        drain->quiet_since = now;
    }
    /* A late poll can observe both deadlines. Completed silence takes priority. */
    if (now - drain->quiet_since >= QUIET_MS) {
        drain->finished = 0;
        return TRANSFER_DRAIN_RESUME;
    }
    return now - drain->finished > DRAIN_MS ? TRANSFER_DRAIN_DROP : TRANSFER_DRAIN_WAIT;
}

int connection_set_idle_limit(ConnectionPolicy *policy, uint64_t seconds) {
    if (seconds > CONNECTION_MAX_SECONDS) {
        return 0;
    }
    policy->idle_seconds = (uint32_t)seconds;
    return 1;
}

int connection_set_level_limit(ConnectionPolicy *policy, unsigned level, uint64_t seconds) {
    if (level >= CONNECTION_LEVEL_COUNT || seconds > CONNECTION_MAX_SECONDS) {
        return 0;
    }
    policy->level_seconds[level] = (uint32_t)seconds;
    return 1;
}

void connection_input(ConnectionClock *clock, uint64_t now) {
    clock->last_input = now;
    clock->idle_warned = 0;
}

/* Both wire modes occupy the connection without ordinary keystrokes. */
static int transfer_active(const ConnectionState *state) {
    return state->binary || state->zmodem;
}

ConnectionTime connection_time_check(const ConnectionPolicy *policy, ConnectionClock *clock,
                                     const ConnectionState *state, uint64_t now) {
    unsigned level = state->user && state->level < CONNECTION_LEVEL_COUNT ? state->level : 0;
    uint64_t limit = state->admin ? 0 : (uint64_t)policy->level_seconds[level] * 1000;
    ConnectionTime result = {.limit_at = limit ? clock->started + limit : 0,
                             .decision = CONNECTION_NONE};
    if (state->closing || !limit) {
        return result;
    }

    /* Door, transfer and secret input suppresses notices, never the hard deadline. */
    uint64_t elapsed = connection_elapsed(now, clock->started);
    if (elapsed >= limit + (uint64_t)policy->grace_seconds * 1000) {
        result.decision = CONNECTION_DROP;
    } else if (state->door || transfer_active(state) || state->secret) {
        return result;
    } else if (elapsed >= limit && !clock->time_grace) {
        clock->time_grace = 1;
        result.decision = CONNECTION_GRACE;
    } else if (!clock->time_warning &&
               elapsed + (uint64_t)policy->warning_seconds * 1000 >= limit) {
        clock->time_warning = 1;
        result.decision = CONNECTION_WARNING;
    }
    return result;
}
int connection_idle_drained(const ConnectionClock *clock, uint64_t now) {
    return clock->idle_close && now >= clock->idle_close;
}

/* The runtime samples activity before dispatch and checks expiry afterwards.
 * Use the same rule on both snapshots. Door and secret input alone do not
 * count as activity, even when they suppress a time-limit notice. */
static int counts_as_input(const ConnectionState *state) {
    return state->pending || transfer_active(state);
}

void connection_busy_activity(ConnectionClock *clock, const ConnectionState *state, uint64_t now) {
    if (counts_as_input(state)) {
        connection_input(clock, now);
    }
}

static ConnectionDecision idle_event(const ConnectionPolicy *policy, const ConnectionClock *clock,
                                     uint64_t now) {
    if (!policy->idle_seconds) {
        return CONNECTION_NONE;
    }
    uint64_t elapsed = connection_elapsed(now, clock->last_input);
    uint64_t limit = (uint64_t)policy->idle_seconds * 1000;
    if (elapsed >= limit) {
        return CONNECTION_CLOSE;
    }
    uint64_t warning = policy->idle_seconds > 120 ? 60000 : limit / 2;
    return !clock->idle_warned && elapsed >= limit - warning ? CONNECTION_WARNING : CONNECTION_NONE;
}

int connection_idle_needs_state(const ConnectionPolicy *policy, const ConnectionClock *clock,
                                uint64_t now) {
    return idle_event(policy, clock, now) != CONNECTION_NONE;
}

ConnectionDecision connection_idle_check(const ConnectionPolicy *policy, ConnectionClock *clock,
                                         const ConnectionState *state, uint64_t now) {
    ConnectionDecision event = idle_event(policy, clock, now);
    if (event == CONNECTION_NONE || state->admin || state->closing || counts_as_input(state)) {
        return CONNECTION_NONE;
    }
    if (event == CONNECTION_CLOSE) {
        clock->idle_close = now + 1000;
    } else if (event == CONNECTION_WARNING) {
        if (!state->menu || state->secret) {
            return CONNECTION_NONE;
        }
        clock->idle_warned = 1;
    }
    return event;
}

ConnectionMode connection_mode(const ConnectionState *state) {
    return state->door      ? CONNECTION_DOOR
           : state->zmodem  ? CONNECTION_ZMODEM
           : state->binary  ? CONNECTION_BINARY
           : state->secret  ? CONNECTION_AUTH
           : state->chat    ? CONNECTION_CHAT
           : state->editing ? CONNECTION_EDITOR
                            : CONNECTION_BBS;
}
void connection_shutdown_schedule(ConnectionShutdown *state, uint64_t now, unsigned seconds,
                                  const char *reason) {
    state->at = now + (uint64_t)seconds * 1000;
    state->drain = 0;
    snprintf(state->reason, sizeof(state->reason), "%s", reason);
}
void connection_shutdown_cancel(ConnectionShutdown *state) {
    memset(state, 0, sizeof(*state));
}
unsigned connection_shutdown_remaining(const ConnectionShutdown *state, uint64_t now) {
    return now < state->at ? (unsigned)((state->at - now + 999) / 1000) : 0;
}
ShutdownDecision connection_shutdown_step(ConnectionShutdown *state, uint64_t now) {
    if (state->at && now >= state->at && !state->drain) {
        state->drain = now + 500;
        return SHUTDOWN_DRAIN;
    }
    return state->drain && now >= state->drain ? SHUTDOWN_STOP : SHUTDOWN_WAIT;
}
