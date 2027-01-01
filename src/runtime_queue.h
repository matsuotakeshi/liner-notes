#ifndef LINER_RUNTIME_QUEUE_H
#define LINER_RUNTIME_QUEUE_H

/** @file
 * @brief Bridge between the event loop and the shared worker queue.
 *
 * One event-loop thread owns these operations. Do not re-enter during delivery.
 * The worker copies each request and returns each result by value.
 */
#include "runtime_services.h"
#include "runtime_zmodem.h"
#include "runtime_poll.h"

/**
 * @brief Register the worker wakeup without consuming notifications.
 * @param[in,out] batch Current event-loop poll set, borrowed for this call.
 * @retval 1 The descriptor was added or wakeups are disabled.
 * @retval 0 The poll set is full. Existing entries remain unchanged.
 */
int runtime_queue_watch(RuntimePoll *batch);

/**
 * @brief Build and submit one helper request using the current session identity.
 * @param[in] session Live transfer session borrowed from the event loop.
 * @param[in] generation Helper generation to match when routing the reply.
 * @param[in] line NUL-terminated control line owned by the helper.
 * @retval RUNTIME_ZMODEM_REJECTED Invalid request. Stop the transfer.
 * @retval RUNTIME_ZMODEM_BUSY Submission failed. Keep the line for a fresh attempt.
 * @retval RUNTIME_ZMODEM_QUEUED The worker has a copy. Advance the helper queue.
 * @note Each attempt clears the shared request buffer before returning.
 */
RuntimeZmodemRoute runtime_queue_route(const Session *session, int generation, const char *line);

/**
 * @brief Consume coalesced wakeups and deliver each result before polling again.
 * @param[in] services Borrowed event-loop services. Callbacks can release slots.
 * @pre Delivery must not re-enter this pump or retain the shared result buffer.
 * @post A nonempty drain clears the last result. Account epochs persist across
 * calls, including empty drains and reuse of connection slots.
 */
void runtime_queue_drain(const RuntimeServices *services);

#endif
