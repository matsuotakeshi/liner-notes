#ifndef LINER_VAULT_ACCESS_H
#define LINER_VAULT_ACCESS_H

/** @file
 * @brief Private permission checks on a borrowed vault catalog.
 *
 * The caller holds the journal lock for lookups and decisions and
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

/** Only operations with an explicit management alternative use this gate.
 * Members need every requested bit. Board and publisher checks follow under lock. */
int vault_access_or_manager(const Principal *p, unsigned required);

/** Check delegation from index upwards. Use -1 for global authority only. */
int vault_access_manage(const VaultCatalog *catalog, const Principal *p, int index);

/** Resolve manager, reader or hidden for a known board. */
VaultBoardAccess vault_access_read(const VaultCatalog *catalog, const Principal *p, unsigned index);

/** Reuse only checks already made for this board and principal under this lock. */
int vault_access_upload(const VaultCatalog *catalog, const Principal *p, unsigned index,
                        VaultBoardAccess access);

/** Exact lookup failed. Check the nearest ancestor for delegated management only. */
int vault_access_missing(const VaultCatalog *catalog, const Principal *p, const char *name);

/** Check management by category name. Old files may have no catalog entry. */
int vault_access_category(const VaultCatalog *catalog, const Principal *p, const char *name);

typedef struct {
    const char *name; /* NULL when hiding, "" for the root. */
    int index;        /* -1 when no catalog lookup is needed. */
} VaultDestination;

/** Borrow name and resolve it once. Use the output only on success, under
 * this lock. A missing name in a configured catalog is never a destination. */
int vault_resolve_destination(const VaultCatalog *catalog, const char *name,
                              VaultDestination *dest);

/** Check upload eligibility of a resolved destination. */
int vault_access_destination(const VaultCatalog *catalog, const Principal *p,
                             const VaultDestination *dest);

/** Require an exact destination when configured, management of both categories
 * and a non-menu target. Both validated paths are borrowed and non-NULL. */
int vault_access_copy(const VaultCatalog *catalog, const Principal *p, const char *source,
                      const char *target);

/** Check management on the source and the resolved destination, if any. */
int vault_access_pair(const VaultCatalog *catalog, const Principal *p, const char *source,
                      const VaultDestination *dest);

typedef enum { VAULT_FILE_READ, VAULT_FILE_UPLOAD } VaultFileRequirement;

/** Check a stored file or reservation, including pre-catalog categories. */
int vault_access_existing(const VaultCatalog *catalog, const Principal *p, const char *name,
                          VaultFileRequirement requirement);

/** After the operation gate, check a validated property change on a borrowed entry. */
int vault_access_property(const VaultCatalog *catalog, const Principal *p, const VaultEntry *entry,
                          VaultProperty kind);

/** Check reclaim rights on a borrowed entry, including on a cleanup retry. */
int vault_access_reclaim(const VaultCatalog *catalog, const Principal *p, const VaultEntry *entry);

#endif
