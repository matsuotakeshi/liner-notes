#ifndef LINER_VAULT_ACCESS_H
#define LINER_VAULT_ACCESS_H

/** @file
 * @brief Private permission checks on a borrowed vault catalog.
 *
 * The caller holds the journal lock, resolves stable board indices and
 * checks operation capabilities. No file lookup or grant changes here.
 */
#include "vault_catalog.h"

/* A decision belongs to one resolved board and one principal under the
 * journal lock. Do not cache it in the shared catalog or across requests. */
typedef enum {
    VAULT_ACCESS_UNCHECKED,
    VAULT_ACCESS_NOT_MANAGER, /* Delegation checked, read path still unknown. */
    VAULT_ACCESS_HIDDEN,
    VAULT_ACCESS_READER,
    VAULT_ACCESS_MANAGER
} VaultBoardAccess;

/** Validate the subject and require all requested capability bits. */
int vault_capable(const Principal *p, unsigned cap);

/** Check delegation from index upwards. Use -1 for global authority only. */
int vault_access_manage(const VaultCatalog *catalog, const Principal *p, int index);

/** Check ACLs and password grants through the root without a manager override. */
int vault_access_read_path(const VaultCatalog *catalog, const Principal *p, unsigned index);

/** Resolve manager, reader or hidden for a known board. */
VaultBoardAccess vault_access_read(const VaultCatalog *catalog, const Principal *p, unsigned index);

/** Reuse only checks already made for this board and principal under this lock. */
int vault_access_upload(const VaultCatalog *catalog, const Principal *p, unsigned index,
                        VaultBoardAccess access);

#endif
