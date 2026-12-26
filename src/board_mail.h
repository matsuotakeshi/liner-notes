#ifndef LINER_BOARD_MAIL_H
#define LINER_BOARD_MAIL_H

/** @file
 * @brief Mail operations private to the board worker. The dispatcher supplies
 * the session identity. Mail Core checks the actor and access to each object.
 * All arguments are borrowed for this job only.
 */
#include "operation.h"

/** Handle a member mail or attachment transfer request after the login check. */
void board_mail_execute(const BoardRequest *request, BoardResult *result);

/** Deliver to the configured SYSOP through the existing mail service. */
void board_mail_sysop(const BoardRequest *request, BoardResult *result);

/** Import mail or return attachment IDs, preserving separate disabled replies. */
void board_mail_resources(const BoardRequest *q, BoardResult *r);

#endif
