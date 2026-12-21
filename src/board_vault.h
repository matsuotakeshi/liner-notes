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

typedef enum { BOARD_GROUP_NAMED_ACCOUNTS, BOARD_GROUP_ALL_SLOTS } BoardGroupScope;

/** Publish a successful move synchronously on the board worker. Core bounds
 * through by MEMBER_MAX. Match its inclusive epoch update range and preserve
 * the issuing session's new epoch. The caller owns the board refresh flag. */
void board_vault_publish_group_move(BoardResult *r, BoardGroupScope scope, uint32_t through,
                                    uint32_t actor_epoch);

#endif
