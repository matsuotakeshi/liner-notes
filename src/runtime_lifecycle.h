#ifndef LINER_RUNTIME_LIFECYCLE_H
#define LINER_RUNTIME_LIFECYCLE_H

/** @file
 * @brief Start and dispose sessions on sockets already attached to a slot.
 */
#include "runtime_options.h"
#include "runtime_peers.h"

/** Owned by serve for one event loop. Both listeners use the same station
 * defaults, UI registry, shutdown schedule and transfer sequence.
 */
typedef struct {
    RuntimePeers *peers;
    const RuntimeSessionDefaults defaults;
    const SessionUiConfig *ui;
    RuntimeTransferLauncher launcher;
    ConnectionShutdown shutdown;
} RuntimeSessions;

typedef enum {
    RUNTIME_START_READY,
    RUNTIME_START_REJECTED,  /**< Reject this connection only. */
    RUNTIME_START_LOG_FAILED /**< The event loop must also report failure. */
} RuntimeStart;

/** Open the channel before issuing an ID. Publish only a registered session.
 * @param c Attached connection in the session table. The caller retains ownership on all paths.
 * @param authenticate Callback for subsequent SSH authentication.
 * @param now_ms Read the monotonic clock separately at each phase.
 * @return On either failure the caller must follow the normal disconnect path.
 */
RuntimeStart runtime_connection_start(Connection *c, LnSshServer *ssh,
                                      const RuntimeSessions *sessions, LnSshAuth authenticate,
                                      uint64_t (*now_ms)(void));

/** Called once after recording the disconnect, even on partial startup.
 * Release the slot only after stopping its helpers and disposing all state.
 */
void runtime_connection_dispose(Connection *c);

#endif
