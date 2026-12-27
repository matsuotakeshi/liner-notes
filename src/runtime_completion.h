#ifndef LINER_RUNTIME_COMPLETION_H
#define LINER_RUNTIME_COMPLETION_H

/** @file
 * @brief Ordered delivery of one completed worker operation on the event loop.
 */
#include "runtime_services.h"

/** Apply service actions and committed changes before delivering the reply.
 * @param services Borrowed event-loop table, shutdown state, clock, drop and login history hooks.
 * @param epochs Persistent account watermarks, borrowed for this call.
 * @param result Mutable worker result. No pointers into it are retained.
 * A failed transport response can release the originating slot synchronously.
 */
void runtime_complete_result(const RuntimeServices *services, SessionAccountEpochs *epochs,
                             BoardResult *result);

#endif
