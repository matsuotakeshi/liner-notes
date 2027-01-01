#ifndef LINER_RUNTIME_COMPLETION_H
#define LINER_RUNTIME_COMPLETION_H

/** @file
 * @brief Ordered delivery of one completed worker operation on the event loop.
 */
#include "runtime_services.h"

/**
 * @brief Handle service actions and committed changes before routing one reply.
 * @param[in] services Event-loop services and callbacks borrowed for this call.
 * @param[in,out] epochs Persistent account watermarks shared across completions.
 * @param[in,out] result Worker reply borrowed until delivery returns. Service
 * actions, kick counts and login history may update the reply in place.
 * @note Transfer control skips ordinary effects. For other replies the effects
 * survive requester disconnect. Resolve the slot after service actions.
 * @warning A service action or failed transport response can release a slot
 * synchronously. Callers must check ownership again before using the slot.
 */
void runtime_complete_result(const RuntimeServices *services, SessionAccountEpochs *epochs,
                             BoardResult *result);

#endif
