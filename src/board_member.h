#ifndef LINER_BOARD_MEMBER_H
#define LINER_BOARD_MEMBER_H

/** @file
 * @brief Member requests private to the single board worker.
 * The caller owns both arguments. No pointers are retained after return.
 */
#include "operation.h"

/** Handle lifecycle, rights and role requests after session validation.
 * Return 1 for a handled request, including rejection, or 0 for another service.
 */
int board_member_service(const BoardRequest *q, BoardResult *r);

/** Handle Z only after the article dispatcher has declined the action. */
void board_member_extra(const BoardRequest *q, BoardResult *r);

/** Handle member operations after the worker's moderation health check.
 * Return 1 even on rejection. Return 0 without changing r for another operation.
 */
int board_member_execute(const BoardRequest *q, BoardResult *r);

/** Save a menu mode or begin or commit an actor-owned reading window. */
void board_member_settings(const BoardRequest *q, BoardResult *r);

/** Read or annotate an application after the worker administrator gate. */
void board_member_application(const BoardRequest *q, BoardResult *r);

#endif
