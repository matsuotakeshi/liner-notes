#ifndef LINER_CONNECTION_CORE_H
#define LINER_CONNECTION_CORE_H
#include <stdint.h>
#include <stddef.h>
/* Event-loop owned. Clock values are monotonic milliseconds. This module makes
 * decisions only; adapters retain authentication, IO, cleanup and translation. */
enum { CONNECTION_LEVEL_COUNT = 6, CONNECTION_MAX_SECONDS = 86400 };
typedef struct {
    uint32_t idle_seconds;
    uint32_t level_seconds[CONNECTION_LEVEL_COUNT];
    uint32_t warning_seconds;
    uint32_t grace_seconds;
} ConnectionPolicy;

/**
 * Set the idle timeout in seconds. Zero disables the timeout.
 * @return 1 on success, 0 for an out-of-range duration with policy unchanged.
 */
int connection_set_idle_limit(ConnectionPolicy *policy, uint64_t seconds);

/**
 * Set the session limit for one level in seconds. Zero disables that limit.
 * @return 1 on success, 0 for an invalid level or duration with policy unchanged.
 */
int connection_set_level_limit(ConnectionPolicy *policy, unsigned level, uint64_t seconds);

typedef struct {
    uint64_t started, last_input, idle_close;
    int idle_warned, time_warning, time_grace;
} ConnectionClock;
typedef struct {
    uint32_t user;
    unsigned level;
    int admin, closing, door, zmodem, binary, pending, secret, menu, chat, editing;
} ConnectionState;
typedef enum {
    CONNECTION_NONE,
    CONNECTION_WARNING,
    CONNECTION_GRACE,
    CONNECTION_CLOSE,
    CONNECTION_DROP
} ConnectionDecision;
/* The deadline excludes grace and remains available when notices are suppressed. */
typedef struct {
    uint64_t limit_at; /* Monotonic milliseconds, zero for an unlimited session. */
    ConnectionDecision decision;
} ConnectionTime;
/* The transport owns the byte array. Zero-initialize these offsets and keep
 * the same capacity until reset. highwater includes consumed data to erase. */
typedef struct {
    size_t head, queued, highwater;
} ConnectionOutput;

/** Append all or nothing. Input must not alias the output array. */
int connection_output_append(ConnectionOutput *queue, unsigned char *buffer, size_t capacity,
                             const unsigned char *data, size_t size);
/** Advance past bytes accepted by the transport, leaving the rest in place. */
int connection_output_consume(ConnectionOutput *queue, size_t size);

/* Allow another producer step while at least half the queue is free.
 * Each write must still fit the remaining space. */
static inline int connection_output_ready(size_t queued, size_t capacity) {
    return queued <= capacity / 2;
}

/* Bytes per read, independent of transport and the configured line limit. */
size_t connection_receive_window(size_t used, size_t capacity);
/* Limit the next application read by output pressure. Poll teardown must
 * still use the original window: a paused read does not mean input is full. */
static inline size_t connection_read_budget(size_t window, size_t queued, size_t output_capacity) {
    return connection_output_ready(queued, output_capacity) ? window : 0;
}

/** Snapshot before polling. window excludes output pressure. Sizes are in bytes. */
typedef struct {
    size_t window;
    size_t queued;
    size_t output_capacity;
    int closing;
    int ssh_input_held;
    int zmodem;
} ConnectionPollInput;

/** The drop decision applies to all transports. SSH owns its socket interests. */
typedef struct {
    int drop;
    int plain_read;
    int plain_write;
} ConnectionPollPlan;

/** Decide teardown and plain socket interests from the same queue snapshot.
 * A held consumer can resume even with a full input buffer. A dropped slot
 * requests neither direction. Does not consume input or advance the queue. */
ConnectionPollPlan connection_poll_plan(ConnectionPollInput input);

/* Reduce a nonnegative poll budget in milliseconds across all active slots. */
int connection_poll_timeout(int budget, int zmodem, int input_ready, uint64_t wake, uint64_t now);

void connection_input(ConnectionClock *, uint64_t);
ConnectionTime connection_time_check(const ConnectionPolicy *policy, ConnectionClock *clock,
                                     const ConnectionState *state, uint64_t now);
int connection_idle_drained(const ConnectionClock *, uint64_t);
void connection_busy_activity(ConnectionClock *, const ConnectionState *, uint64_t);
/** Check the clock only. Zero guarantees no idle action for this instant.
 * Otherwise sample the current session and call connection_idle_check, which
 * independently verifies the time and exemptions before changing the clock.
 */
int connection_idle_needs_state(const ConnectionPolicy *policy, const ConnectionClock *clock,
                                uint64_t now);
ConnectionDecision connection_idle_check(const ConnectionPolicy *, ConnectionClock *,
                                         const ConnectionState *, uint64_t);
uint64_t connection_elapsed(uint64_t, uint64_t);

/* Time out trailing transfer bytes separately from the session idle clock. */
typedef struct {
    uint64_t finished; /* Zero outside the drain interval. */
    uint64_t quiet_since;
} ConnectionTransferDrain;
typedef enum {
    TRANSFER_DRAIN_WAIT,
    TRANSFER_DRAIN_RESUME,
    TRANSFER_DRAIN_DROP
} TransferDrainDecision;

/** Start waiting for quiet on either a completed transfer or a failed start. */
void connection_transfer_end(ConnectionTransferDrain *drain, uint64_t now);
/** After discarding trailing input, decide whether to resume terminal processing. */
TransferDrainDecision connection_transfer_step(ConnectionTransferDrain *drain, uint64_t now,
                                               int discarded);

typedef enum {
    CONNECTION_BBS,
    CONNECTION_EDITOR,
    CONNECTION_CHAT,
    CONNECTION_AUTH,
    CONNECTION_BINARY,
    CONNECTION_ZMODEM,
    CONNECTION_DOOR
} ConnectionMode;
ConnectionMode connection_mode(const ConnectionState *);
/* Trusted administrative snapshot: contains no secrets or borrowed pointers. */
typedef struct {
    unsigned long id;
    ConnectionMode mode;
    int telnet; /* 0 RAW, 1 TELNET, 2 SSH */
    char login[33], peer[64];
    uint64_t elapsed, idle, rx, tx;
    size_t queued;
    unsigned columns, rows;
} ConnectionSummary;

typedef struct {
    uint64_t at, drain;
    char reason[513];
} ConnectionShutdown;
typedef enum { SHUTDOWN_WAIT, SHUTDOWN_DRAIN, SHUTDOWN_STOP } ShutdownDecision;
/* Invoked only for an already authorized/audited ActivityControl effect. */
void connection_shutdown_schedule(ConnectionShutdown *, uint64_t, unsigned, const char *);
void connection_shutdown_cancel(ConnectionShutdown *);
unsigned connection_shutdown_remaining(const ConnectionShutdown *, uint64_t);
ShutdownDecision connection_shutdown_step(ConnectionShutdown *, uint64_t);
#endif
