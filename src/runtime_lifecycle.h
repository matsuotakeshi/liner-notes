#ifndef LINER_RUNTIME_LIFECYCLE_H
#define LINER_RUNTIME_LIFECYCLE_H

/** @file
 * @brief Start and dispose sessions on sockets already attached to a slot.
 */
#include "runtime_options.h"
#include "runtime_peers.h"
#include "runtime_records.h"

/** Owned by serve for one event loop. Both listeners use the same station
 * defaults, UI registry, shutdown schedule and transfer sequence.
 */
typedef struct {
    RuntimePeers *peers;                   /**< Borrowed table shared by both listeners. */
    const RuntimeSessionDefaults defaults; /**< Station options applied at connection startup. */
    const SessionUiConfig *ui;             /**< Borrowed UI registry and selection policy. */
    RuntimeTransferLauncher launcher;      /**< Shared helper settings and generation. */
    ConnectionShutdown shutdown;           /**< Drain state and pending shutdown notice. */
} RuntimeSessions;

/** Outcome of starting a single attached socket. */
typedef enum {
    RUNTIME_START_READY,     /**< Session published to the vault worker. */
    RUNTIME_START_REJECTED,  /**< Reject this connection only. */
    RUNTIME_START_LOG_FAILED /**< The event loop must also report failure. */
} RuntimeStart;

/**
 * @brief Open the channel before issuing an ID. Publish only a registered session.
 * @param c Attached connection in the session table. The caller retains ownership on all paths.
 * @param ssh Borrowed server for the SSH listener, or NULL for a plain connection.
 * @param sessions Station defaults, UI registry, launcher and shutdown schedule.
 * @param authenticate Callback for subsequent SSH authentication.
 * @param now_ms Read the monotonic clock separately at each phase.
 * @return RUNTIME_START_READY on publication, RUNTIME_START_LOG_FAILED on record failure,
 *         or RUNTIME_START_REJECTED otherwise. Both failures require normal teardown.
 */
RuntimeStart runtime_connection_start(Connection *c, LnSshServer *ssh,
                                      const RuntimeSessions *sessions, LnSshAuth authenticate,
                                      uint64_t (*now_ms)(void));

/**
 * @brief Record a disconnect and release the attached slot, even on partial startup.
 * @param c Attached slot or an already vacant slot. Do not reuse a stale pointer
 *          after the slot has been reassigned to another connection.
 * @param now_ms Monotonic clock for the final journal operations.
 * @return Recording status after all resources have been released. A vacant
 *         slot needs no work and returns RUNTIME_RECORDS_OK.
 */
RuntimeRecordResult runtime_connection_dispose(Connection *c, uint64_t (*now_ms)(void));

#endif
