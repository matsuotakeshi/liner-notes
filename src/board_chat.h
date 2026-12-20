#ifndef LINER_BOARD_CHAT_H
#define LINER_BOARD_CHAT_H

/** @file
 * @brief Member-side chat requests private to the single board worker.
 */
#include "operation.h"

/** Handle & after feature, session and moderation checks.
 * The worker owns both arguments. This call retains no pointers and does not
 * deliver messages or disconnect chat participants.
 */
void board_chat_execute(const BoardRequest *q, BoardResult *r);

#endif
