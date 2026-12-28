#ifndef LINER_VAULT_DESTINATION_H
#define LINER_VAULT_DESTINATION_H

/** @file
 * @brief Private lock contract for destination-first vault operations.
 *
 * Registration and board changes validate a destination before examining
 * capacity or the source entry. Copies deliberately use source-first order.
 */
#include "vault_access.h"
#include "vault.h"

typedef enum { VAULT_RESOLVE_TARGET, VAULT_REQUIRE_UPLOAD } VaultDestinationRule;

typedef struct {
    int index_fd;
    VaultDestination target;
} VaultLockedDestination;

/** Refresh and resolve the target under one index lock. Only a successful
 * caller owns index_fd and must close it after using the target. Import and
 * category changes check management separately. Copy checks its source first.
 */
VaultResult vault_lock_destination(Vault *v, const Principal *p, const char *name,
                                    VaultDestinationRule rule, VaultLockedDestination *locked);

#endif
