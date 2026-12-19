#ifndef LINER_BOARD_AUTHENTICATION_H
#define LINER_BOARD_AUTHENTICATION_H

/** @file
 * @brief Authentication requests private to the single board worker.
 */
#include "operation.h"

/** Run after the worker's availability checks, before checking an existing session.
 * The caller owns the initialized result and cleanses the job credentials.
 * Return 1 even on rejection, or 0 without changing r for another operation.
 */
int board_authentication_execute(const BoardRequest *q, BoardResult *r);

#endif
