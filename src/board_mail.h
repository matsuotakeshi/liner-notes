#ifndef LINER_BOARD_MAIL_H
#define LINER_BOARD_MAIL_H

/** @file
 * @brief Mail operations private to the board worker. The dispatcher supplies
 * the session identity. Mail Core checks the actor and access to each object.
 * All arguments are borrowed for this job only.
 */
#include "operation.h"
#include "mail_core.h"

/** Handle a member mail or attachment transfer request after the login check. */
void board_mail_execute(const BoardRequest *request, BoardResult *result);

/** Deliver to the configured SYSOP through the existing mail service. */
void board_mail_sysop(const BoardRequest *request, BoardResult *result);

/** Map an unsuccessful mail operation, including import and attachment batch.
 * The worker must discard the result on MAIL_CORE_BODY_STORAGE.
 */
void board_mail_failure(const BoardRequest *request, MailOutcome outcome, BoardResult *result);

#endif
