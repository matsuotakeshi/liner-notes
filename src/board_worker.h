#ifndef LINER_BOARD_WORKER_H
#define LINER_BOARD_WORKER_H

/** @file
 * @brief Private lifecycle and job boundary for the single board worker.
 */
#include "operation.h"

/** @brief Prepare the wakeup channel before either worker starts.
 * @return Nonzero for a ready nonblocking pipe or the Windows polling path.
 * Zero on failure with no pipe left open.
 */
int board_completion_open(void);

/** @brief Release both ends after both producers stop or during startup rollback.
 * @note Safe when the channel is already closed.
 */
void board_completion_close(void);

/** @brief Clear conference slots and start the board thread once.
 * @pre The caller owns the open stores and has initialized the wakeup mechanism.
 * @return Nonzero if started and requiring a join. Zero on thread setup failure.
 */
int board_worker_start(void);

/** @brief Drain pending jobs and disconnect saves, then join the board thread.
 * @pre Stop producers first. Join once after successful start, before vault shutdown.
 * @note Uncollected replies are not delivered by this operation.
 */
void board_worker_join(void);

/** @brief Read the main loop's lifecycle gate outside startup and shutdown.
 * @return Nonzero after both workers start and until shutdown completes.
 * @warning This flag does not synchronize concurrent lifecycle changes.
 */
int board_worker_running(void);

/** @brief Dispatch one running slot outside the queue lock and record the outcome.
 * @param[in,out] q Worker-owned request. Both password buffers are cleared before return.
 * @param[out] r Result owned by the same slot. If deferred, only the vault publishes a reply.
 * @note Neither object may be borrowed after the worker recycles the slot.
 */
void board_process_job(BoardRequest *q, BoardResult *r);

/** @brief Attempt a disconnect preference save without publishing a reply.
 * @param[in] q Borrowed queue copy, freed by the worker after this call.
 */
void board_process_disconnect(const BoardRequest *q);

#endif
