#ifndef LINER_BOARD_VAULT_H
#define LINER_BOARD_VAULT_H

/** @file
 * @brief Member resolution and handoff to the vault worker.
 */
#include "operation.h"

/** Handle a vault operation after board feature, session and moderation checks.
 * Both arguments belong to the board worker. Only a queued request defers
 * its result. Binary entry completes here without queuing any vault I/O.
 */
void board_vault_execute(const BoardRequest *q, BoardResult *r);

#endif
