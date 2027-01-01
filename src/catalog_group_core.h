#ifndef CATALOG_GROUP_CORE_H
#define CATALOG_GROUP_CORE_H
#include "catalog_core.h"
#include "group_epoch.h"

/**
 * @file
 * @brief Worker operations on board delegation and group membership.
 *
 * Both operations recheck station administrator authority using the session
 * identity and epoch. They do not accept client privilege flags.
 */

/** @brief Outcome of permission checks, preflight and storage updates. */
typedef enum {
    GROUP_CORE_OK,
    GROUP_CORE_ADMIN_REQUIRED,
    GROUP_CORE_REVOKED,
    GROUP_CORE_MEMBER_STORAGE,
    GROUP_CORE_MODERATION_STORAGE,
    GROUP_CORE_POLICY_STORAGE,
    GROUP_CORE_CATALOG_STORAGE,
    GROUP_CORE_SETTINGS_STORAGE,
    GROUP_CORE_INVALID
} CatalogGroupOutcome;

/**
 * @brief Delegate a group listed in the board's own ACL or clear local delegations.
 * @param[in] actor Trusted session identity.
 * @param[in] board Existing board ID.
 * @param[in] group Number from 1 to 100. Internal callers can pass zero to clear
 *                  the board's delegations. The terminal parser rejects zero.
 * @return GROUP_CORE_OK on success or the authority, input or storage error.
 */
CatalogGroupOutcome catalog_group_delegate(const CatalogActor *actor, uint32_t board,
                                           unsigned group);

/** @brief Account range and initiating session epoch to publish once after a move. */
typedef GroupEpochChange CatalogGroupChange;

/**
 * @brief Replace a board ACL group and migrate memberships across all accounts.
 *
 * Recovery can finish an interrupted move. After success the worker must notify
 * the vault for slots 1 through the returned bound, including vacant slots,
 * revoke other sessions and retain the actor's new epoch for the issuing session.
 * @param[in] actor Trusted session identity.
 * @param[in] board Board whose ACL and delegation records are updated.
 * @param[in] from Source group in this board's own ACL.
 * @param[in] to Different destination group in the supported range.
 * @param[out] out Required caller-owned result, separate from actor and cleared on failure.
 * @return GROUP_CORE_OK after advancing epochs or the reason for failure.
 *         A storage error does not imply that all writes were rolled back.
 */
CatalogGroupOutcome catalog_group_move(const CatalogActor *actor, uint32_t board, unsigned from,
                                       unsigned to, CatalogGroupChange *out);
#endif
