#ifndef LINER_CONNECTION_CORE_H
#define LINER_CONNECTION_CORE_H
#include <stdint.h>
#include <stddef.h>

/** @file
 * @brief Session deadlines, transport budgets and administrative transitions.
 *
 * The event loop owns state and supplies nondecreasing monotonic milliseconds.
 * Callers validate authorization, perform I/O, present notices and release slots.
 */

/** Number of configured levels and upper bound for a single timeout. */
enum { CONNECTION_LEVEL_COUNT = 6, CONNECTION_MAX_SECONDS = 86400 };

/** Time limits in seconds, shared across connections. */
typedef struct {
    uint32_t idle_seconds;                          /**< Inactivity timeout, zero disables it. */
    uint32_t level_seconds[CONNECTION_LEVEL_COUNT]; /**< Per-level session limits. */
    uint32_t warning_seconds;                       /**< Lead time for the session warning. */
    uint32_t grace_seconds;                         /**< Extension before the hard cutoff. */
} ConnectionPolicy;

/**
 * @brief Set the inactivity timeout.
 * @param[in,out] policy Configuration under construction.
 * @param[in] seconds Duration up to CONNECTION_MAX_SECONDS, zero to disable.
 * @return One on success. Invalid durations return zero without changes.
 */
int connection_set_idle_limit(ConnectionPolicy *policy, uint64_t seconds);

/**
 * @brief Set the session limit for one level.
 * @param[in,out] policy Configuration under construction.
 * @param[in] level Zero-based index below CONNECTION_LEVEL_COUNT.
 * @param[in] seconds Duration up to CONNECTION_MAX_SECONDS, zero to disable.
 * @return One on success. Invalid levels or durations return zero without changes.
 */
int connection_set_level_limit(ConnectionPolicy *policy, unsigned level, uint64_t seconds);

/** Per-session timestamps and independent one-shot notices. */
typedef struct {
    uint64_t started;    /**< Session origin, unaffected by later activity. */
    uint64_t last_input; /**< Latest input or qualifying activity. */
    uint64_t idle_close; /**< Deadline for draining an idle close, zero if unset. */
    int idle_warned;     /**< Cleared by activity. */
    int time_warning;    /**< Session warning issued. */
    int time_grace;      /**< Grace notice issued. */
} ConnectionClock;

/** Snapshot for one event-loop decision. Sample again after dispatch. */
typedef struct {
    uint32_t user;  /**< Member number, zero before login. */
    unsigned level; /**< Current member level. */
    int admin;      /**< Administrator time exemptions apply. */
    int closing;    /**< Already closing. */
    int door;       /**< External application active. */
    int zmodem;     /**< ZMODEM transfer active. */
    int binary;     /**< Other binary transfer active. */
    int pending;    /**< Waiting for worker completion. */
    int secret;     /**< Secret input or SSH negotiation. */
    int menu;       /**< Eligible to receive an idle warning. */
    int chat;       /**< Chat active. */
    int editing;    /**< Editor active. */
} ConnectionState;

/** Event for the caller to apply, including orderly close or immediate drop. */
typedef enum {
    CONNECTION_NONE,
    CONNECTION_WARNING,
    CONNECTION_GRACE,
    CONNECTION_CLOSE,
    CONNECTION_DROP
} ConnectionDecision;

/** Session limit remains visible even when notices are suppressed. */
typedef struct {
    uint64_t limit_at;           /**< Deadline before grace in milliseconds, zero if unlimited. */
    ConnectionDecision decision; /**< Action for this check. */
} ConnectionTime;

/** Zero-initialize with the transport buffer. Keep its capacity fixed until reset. */
typedef struct {
    size_t head;      /**< Offset of the unsent suffix. */
    size_t queued;    /**< Number of bytes awaiting transmission. */
    size_t highwater; /**< Erase through this exclusive bound, including consumed data. */
} ConnectionOutput;

/**
 * @brief Append all bytes, compacting the unsent suffix only when needed.
 * @param[in,out] queue Offsets for this buffer.
 * @param[in,out] buffer Transport-owned byte array.
 * @param[in] capacity Total bytes in the array.
 * @param[in] data Source bytes for this call, disjoint from the array.
 * @param[in] size Number of bytes to copy.
 * @return One on success. Insufficient space returns zero without changes.
 */
int connection_output_append(ConnectionOutput *queue, unsigned char *buffer, size_t capacity,
                             const unsigned char *data, size_t size);

/**
 * @brief Advance past bytes accepted by the transport without moving data.
 * @param[in,out] queue Pending range. The erasure bound survives an empty queue.
 * @param[in] size Confirmed byte count, zero if no progress.
 * @return One on success, zero without changes if size exceeds queued bytes.
 */
int connection_output_consume(ConnectionOutput *queue, size_t size);

/**
 * @brief Check output pressure before another producer step.
 * @param[in] queued Unsent bytes.
 * @param[in] capacity Total output capacity in bytes.
 * @return Nonzero at or below half capacity. Each append must still fit.
 */
static inline int connection_output_ready(size_t queued, size_t capacity) {
    return queued <= capacity / 2;
}

/**
 * @brief Bound an application read independently of output pressure.
 * @param[in] used Occupied input bytes.
 * @param[in] capacity Total input capacity in bytes.
 * @return Available room capped at 512 bytes, zero at or above capacity.
 */
size_t connection_receive_window(size_t used, size_t capacity);

/**
 * @brief Pause reads when output pressure is high.
 * @param[in] window Input room before pressure checks. Retain it for teardown decisions.
 * @param[in] queued Unsent bytes.
 * @param[in] output_capacity Total output capacity in bytes.
 * @return The input window when ready, zero otherwise.
 */
static inline size_t connection_read_budget(size_t window, size_t queued, size_t output_capacity) {
    return connection_output_ready(queued, output_capacity) ? window : 0;
}

/** Snapshot before polling. Sizes are in bytes. */
typedef struct {
    size_t window;          /**< Input room before applying output pressure. */
    size_t queued;          /**< Unsent bytes. */
    size_t output_capacity; /**< Total output capacity. */
    int closing;            /**< No further plain reads. */
    int ssh_input_held;     /**< SSH can resume consumption later. */
    int zmodem;             /**< Transfer owns input. */
} ConnectionPollInput;

/** Teardown applies to all transports. SSH manages its own socket interests. */
typedef struct {
    int drop;        /**< Release this slot. */
    int plain_read;  /**< Watch a plain socket for input. */
    int plain_write; /**< Watch a plain socket for output. */
} ConnectionPollPlan;

/**
 * @brief Derive teardown and plain socket interests without advancing queues.
 * @param[in] input Current queue and transport snapshot.
 * @return A dropped slot requests neither direction. Held SSH input and ZMODEM
 *     allow a full input buffer to wait for its consumer.
 */
ConnectionPollPlan connection_poll_plan(ConnectionPollInput input);

/**
 * @brief Reduce the shared poll timeout after advancing this slot.
 * @param[in] budget Remaining wait in milliseconds.
 * @param[in] zmodem Limit a positive wait to one millisecond during transfer.
 * @param[in] input_ready Buffered input requires immediate processing.
 * @param[in] wake Application wake time. Only future timers shorten the wait.
 * @param[in] now Current timestamp.
 * @return Nonnegative timeout, zero for ready input or an exhausted budget.
 */
int connection_poll_timeout(int budget, int zmodem, int input_ready, uint64_t wake, uint64_t now);

/**
 * @brief Refresh activity and rearm the idle warning only.
 * @param[in,out] clock Session clock. Preserves the session start and any pending close.
 * @param[in] now Activity timestamp.
 */
void connection_input(ConnectionClock *clock, uint64_t now);

/**
 * @brief Check session expiry before dispatch.
 * @param[in] policy Level limits and warning and grace intervals.
 * @param[in,out] clock Tracks each notice independently.
 * @param[in] state Current session. Administrators are exempt. Missing users
 *     and out-of-range levels use level zero.
 * @param[in] now Current timestamp.
 * @return Deadline and action. Door, transfer and secret input suppress notices
 *     but do not postpone a hard drop.
 */
ConnectionTime connection_time_check(const ConnectionPolicy *policy, ConnectionClock *clock,
                                     const ConnectionState *state, uint64_t now);

/**
 * @brief Check the grace period for the last idle notice.
 * @param[in] clock Session clock.
 * @param[in] now Current timestamp.
 * @return Nonzero once the idle close deadline is set and reached.
 */
int connection_idle_drained(const ConnectionClock *clock, uint64_t now);

/**
 * @brief Count worker or transfer activity before dispatch can complete it.
 * @param[in,out] clock Session clock. The session start never changes.
 * @param[in] state Snapshot before dispatch. Door or secret input alone does not qualify.
 * @param[in] now Current timestamp.
 */
void connection_busy_activity(ConnectionClock *clock, const ConnectionState *state, uint64_t now);

/**
 * @brief Check whether a fresh session snapshot is needed after dispatch.
 * @param[in] policy Idle limit.
 * @param[in] clock Session clock.
 * @param[in] now Current timestamp.
 * @return Zero rules out idle action now. Otherwise run the full idle check.
 */
int connection_idle_needs_state(const ConnectionPolicy *policy, const ConnectionClock *clock,
                                uint64_t now);

/**
 * @brief Recheck inactivity and exemptions using the current session.
 * @param[in] policy Idle limit.
 * @param[in,out] clock Records a warning or sets a one-second drain deadline.
 * @param[in] state Snapshot after dispatch. Admin, closing and busy sessions are exempt.
 * @param[in] now Current timestamp.
 * @return CLOSE on expiry, WARNING once at an eligible menu outside secret input,
 *     or NONE. The caller queues the notice before marking the session closing.
 */
ConnectionDecision connection_idle_check(const ConnectionPolicy *policy, ConnectionClock *clock,
                                         const ConnectionState *state, uint64_t now);

/**
 * @brief Measure a monotonic interval without unsigned underflow.
 * @param[in] now End timestamp.
 * @param[in] since Start timestamp.
 * @return Elapsed milliseconds, zero for a reversed interval.
 */
uint64_t connection_elapsed(uint64_t now, uint64_t since);

/** Transfer tail timing is independent of session inactivity. */
typedef struct {
    uint64_t finished;    /**< Drain start, zero when inactive. */
    uint64_t quiet_since; /**< Start or last discarded input. */
} ConnectionTransferDrain;

/** Terminal processing can resume only after sufficient silence. */
typedef enum {
    TRANSFER_DRAIN_WAIT,
    TRANSFER_DRAIN_RESUME,
    TRANSFER_DRAIN_DROP
} TransferDrainDecision;

/**
 * @brief Start a fresh drain after a transfer or a failed start.
 * @param[out] drain Both timestamps are replaced.
 * @param[in] now Drain start time.
 */
void connection_transfer_end(ConnectionTransferDrain *drain, uint64_t now);

/**
 * @brief Decide whether to restore the terminal after discarding trailing input.
 * @param[in,out] drain Active drain. RESUME clears the start timestamp.
 * @param[in] now Timestamp no earlier than the previous step.
 * @param[in] discarded Nonzero restarts the quiet period now.
 * @return RESUME after at least 500 ms of silence. Otherwise DROP after more
 *     than 2000 ms total or WAIT within the limit.
 */
TransferDrainDecision connection_transfer_step(ConnectionTransferDrain *drain, uint64_t now,
                                               int discarded);

/** Activity shown in administrative reports. */
typedef enum {
    CONNECTION_BBS,
    CONNECTION_EDITOR,
    CONNECTION_CHAT,
    CONNECTION_AUTH,
    CONNECTION_BINARY,
    CONNECTION_ZMODEM,
    CONNECTION_DOOR
} ConnectionMode;

/**
 * @brief Select one activity label for concurrent session flags.
 * @param[in] state Current snapshot.
 * @return First active mode in Door, ZMODEM, binary, authentication, chat,
 *     editor order, or BBS when none apply.
 */
ConnectionMode connection_mode(const ConnectionState *state);

/** Trusted administrative snapshot with no secrets or borrowed pointers. */
typedef struct {
    unsigned long id;    /**< Connection identifier. */
    ConnectionMode mode; /**< Selected activity. */
    int telnet;          /**< Zero for RAW, one for Telnet, two for SSH. */
    char login[33];      /**< Login or guest label. */
    char peer[64];       /**< Peer label, possibly empty. */
    uint64_t elapsed;    /**< Connected seconds. */
    uint64_t idle;       /**< Seconds since activity. */
    uint64_t rx;         /**< Received bytes. */
    uint64_t tx;         /**< Sent bytes. */
    size_t queued;       /**< Unsent bytes. */
    unsigned columns;    /**< Terminal width. */
    unsigned rows;       /**< Terminal height. */
} ConnectionSummary;

/** Runtime schedule for an already authorized and audited shutdown. */
typedef struct {
    uint64_t at;      /**< Start of shutdown, zero when unscheduled. */
    uint64_t drain;   /**< Deadline for final output, zero until draining starts. */
    char reason[513]; /**< Owned copy of the announcement reason. */
} ConnectionShutdown;

/** Action for the runtime loop to apply. */
typedef enum { SHUTDOWN_WAIT, SHUTDOWN_DRAIN, SHUTDOWN_STOP } ShutdownDecision;

/**
 * @brief Replace a schedule after authorization and audit by the caller.
 * @param[out] state New schedule with the previous drain cleared.
 * @param[in] now Current timestamp.
 * @param[in] seconds Delay before shutdown.
 * @param[in] reason Nonoverlapping NUL-terminated text, copied up to 512 bytes.
 */
void connection_shutdown_schedule(ConnectionShutdown *state, uint64_t now, unsigned seconds,
                                  const char *reason);

/**
 * @brief Clear the schedule, drain deadline and reason after authorized cancellation.
 * @param[out] state Runtime schedule.
 */
void connection_shutdown_cancel(ConnectionShutdown *state);

/**
 * @brief Compute time to the scheduled shutdown, excluding final output.
 * @param[in] state Runtime schedule.
 * @param[in] now Current timestamp.
 * @return Remaining seconds rounded up, zero if due or unscheduled.
 */
unsigned connection_shutdown_remaining(const ConnectionShutdown *state, uint64_t now);

/**
 * @brief Start draining once at or after the scheduled time.
 * @param[in,out] state Records a deadline 500 ms from the first drain decision.
 * @param[in] now Current timestamp.
 * @return DRAIN once, STOP when its deadline is reached, WAIT otherwise.
 */
ShutdownDecision connection_shutdown_step(ConnectionShutdown *state, uint64_t now);
#endif
