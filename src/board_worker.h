#ifndef LINER_BOARD_WORKER_H
#define LINER_BOARD_WORKER_H

/** @file
 * @brief Private lifecycle and job boundary for the single board worker.
 */
#include "operation.h"

/** Open the wakeup channel before either worker starts. Return zero on failure. */
int board_completion_open(void);
/** Close the channel after both producers stop, or during startup rollback. */
void board_completion_close(void);

/** Start the board thread. The caller owns the stores and wakeup channel. */
int board_worker_start(void);
/** Drain both queues and join before stopping the vault worker. */
void board_worker_join(void);
/** Main-loop lifecycle gate. Submission starts only after both workers start. */
int board_worker_running(void);

/** Run without the queue lock. Both objects belong to the running slot.
 * The worker publishes the result unless the vault accepted the job.
 */
void board_process_job(BoardRequest *q, BoardResult *r);
/** Apply a borrowed disconnect save on the worker without publishing a reply. */
void board_process_disconnect(const BoardRequest *q);

#endif
