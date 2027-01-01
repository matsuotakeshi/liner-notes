#ifndef LINER_RUNTIME_SERVICES_H
#define LINER_RUNTIME_SERVICES_H

/** @file
 * @brief Runtime delivery of service requests authorized by the worker.
 */
#include "runtime_peers.h"

/** Borrowed from the event loop. Only the event loop can release a connection.
 * Its drop callback invalidates the target immediately.
 */
typedef struct {
    /** Borrowed table. The event loop owns every slot. */
    const RuntimePeers *peers;
    /** Mutable shutdown schedule shared across iterations. */
    ConnectionShutdown *shutdown;
    /** Sample the monotonic clock in milliseconds. */
    uint64_t (*now_ms)(void);
    /** Release the target synchronously. Recheck slot ownership after this call. */
    void (*drop)(Connection *target);
    /** Only for the member identified by Session Core during login completion. */
    uint64_t (*last_login)(uint32_t user);
} RuntimeServices;

/**
 * @brief Announce shutdown before dropping connections with active transfers.
 * @param[in] services Borrowed event-loop services. The drop callback
 * invalidates each affected connection immediately.
 * @param[in] now Monotonic milliseconds at the shutdown decision.
 * @post Other sessions receive a tick at the same time and enter closing
 * state so the event loop can drain their final output.
 */
void runtime_services_drain(const RuntimeServices *services, uint64_t now);

/**
 * @brief Apply worker-authorized service actions before routing the reply.
 * @param[in] services Borrowed event-loop services and live connections.
 * @param[in,out] result Worker result to update with control feedback, a
 * report or a Door response. An unrelated action keeps its original reply.
 * @note Door handling returns immediately. Otherwise account and access
 * updates precede history, board refresh, reports and control actions.
 * @warning A disconnect can release the requester. Deliver committed effects
 * independently and look up the slot again before routing the reply.
 */
void runtime_services_apply(const RuntimeServices *services, BoardResult *result);

#endif
