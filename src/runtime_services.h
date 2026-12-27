#ifndef LINER_RUNTIME_SERVICES_H
#define LINER_RUNTIME_SERVICES_H

/** @file
 * @brief Runtime delivery of service requests authorized by the worker.
 */
#include "runtime_peers.h"

/** Borrowed for one pass over completed operations. Only the event loop can
 * release a connection. Its drop callback invalidates the target immediately.
 */
typedef struct {
    const RuntimePeers *peers;
    ConnectionShutdown *shutdown;
    uint64_t (*now_ms)(void);
    void (*drop)(Connection *target);
    /** Only for the member identified by Session Core during login completion. */
    uint64_t (*last_login)(uint32_t user);
} RuntimeServices;

/** Visit attached sessions in slot order. Session policy controls presentation. */
void runtime_services_notify(const RuntimePeers *peers, MessageId id, uint32_t number,
                             const char *body);

/** Handle the service portion of one worker result before transfer routing,
 * committed account effects and delivery to the original session. The caller
 * must look up the requester again after a possible administrative disconnect.
 */
void runtime_services_apply(const RuntimeServices *services, BoardResult *result);

#endif
