#ifndef CATALOG_GROUP_REPOSITORY_H
#define CATALOG_GROUP_REPOSITORY_H
#include <stdint.h>

/**
 * @file
 * @brief Group persistence on the serialized board worker.
 * The Core validates identity, ACL and group values before mutation.
 */

/**
 * @brief Check the worker's settings connection.
 * @return Nonzero if the store is open and has no recorded failure.
 */
int catalog_group_repository_ready(void);

/**
 * @brief Record a delegation or remove all delegations for a board.
 * @param[in] actor Authorized member ID, unused by this settings write.
 * @param[in] board Board ID.
 * @param[in] group Group to insert, or zero to clear the board's delegations.
 * @return 1 on success, including a duplicate insertion, or 0 on storage failure.
 */
int catalog_group_repository_delegate(uint32_t actor, uint32_t board, unsigned group);

/**
 * @brief Store a pending move before updating the ACL and member journals.
 * @param[in] actor Member ID to record with the intent.
 * @param[in] board Board whose ACL and delegation rows will change.
 * @param[in] from Group to replace.
 * @param[in] to Replacement group.
 * @return 1 after replay succeeds or 0 on failure. Durable changes may remain.
 */
int catalog_group_repository_move(uint32_t actor, uint32_t board, unsigned from, unsigned to);

/**
 * @brief Replay pending moves at startup or after recording a move.
 *
 * The delegation update and completion marker share one transaction.
 * Earlier journal writes survive rollback. Only the live caller notifies sessions.
 * @return 1 after all intents are complete or 0 if recovery must stop.
 */
int catalog_group_repository_recover(void);
#endif
