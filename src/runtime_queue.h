#ifndef LINER_RUNTIME_QUEUE_H
#define LINER_RUNTIME_QUEUE_H

/** @file
 * @brief Bridge between the event loop and the shared worker queue.
 *
 * One event-loop thread owns both operations. Do not re-enter during delivery.
 * The worker copies each request and returns each result by value.
 */
#include "runtime_services.h"
#include "runtime_zmodem.h"
#include "runtime_poll.h"

/** Register the completion wakeup, if enabled. Does not consume notifications. */
int runtime_queue_watch(RuntimePoll *batch);

/** Build a fresh transfer control request on every attempt, including retries.
 * The helper retains its control line until the queue accepts a copy.
 */
RuntimeZmodemRoute runtime_queue_route(const Session *session, int generation, const char *line);

/** Consume coalesced notifications before polling. Deliver each result before
 * asking for the next. Account epochs survive empty batches and slot reuse.
 */
void runtime_queue_drain(const RuntimeServices *services);

#endif
