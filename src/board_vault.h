#ifndef LINER_BOARD_VAULT_H
#define LINER_BOARD_VAULT_H

/** @file
 * @brief Member resolution and handoff to the vault worker.
 */
#include "operation.h"
#include "group_epoch.h"

/** Handle a vault operation after board feature, session and moderation checks.
 * Both arguments belong to the board worker. Only a queued request defers
 * its result. Binary entry completes here without queuing any vault I/O.
 */
void board_vault_execute(const BoardRequest *q, BoardResult *r);

/** Publish the Core's successful move synchronously after all epochs advance.
 * Use the returned range unchanged. The caller owns the board refresh flag. */
void board_vault_publish_group_move(BoardResult *r, GroupEpochChange change);

#endif
