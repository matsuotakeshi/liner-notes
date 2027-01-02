#ifndef LINER_VAULT_ACCESS_H
#define LINER_VAULT_ACCESS_H

/** @file
 * @brief Private permission checks on a borrowed vault catalog.
 *
 * The caller holds the journal lock for lookups and decisions and
 * checks operation capabilities. No file lookup or grant changes here.
 */
#include "vault_catalog.h"

/** @brief A decision belongs to one resolved board and one principal under the
 * journal lock. Do not cache it in the shared catalog or across requests. */
typedef enum {
    VAULT_ACCESS_UNCHECKED,   /**< No board decision yet. */
    VAULT_ACCESS_NOT_MANAGER, /**< Delegation checked, read path still unknown. */
    VAULT_ACCESS_HIDDEN,      /**< Read path denied. */
    VAULT_ACCESS_READER,      /**< Full read path allowed. */
    VAULT_ACCESS_MANAGER      /**< Global or delegated management. */
} VaultBoardAccess;

/** @brief Validate the subject and check all requested capabilities.
 * @param[in] p Borrowed principal. NULL or an invalid subject denies access.
 * @param[in] cap Required bit mask. Zero still requires a valid subject.
 * @return One if every bit is present and the subject is valid, zero otherwise.
 */
int vault_capable(const Principal *p, unsigned cap);

/** @brief Check an operation that explicitly allows global management instead.
 * @param[in] p Borrowed principal. NULL or an invalid subject denies access.
 * @param[in] required All bits needed by a non-manager before board and publisher checks.
 * @return One for a valid subject with all required bits or global management, else zero.
 */
int vault_access_or_manager(const Principal *p, unsigned required);

/** @brief Check global authority or a matching SIGOP on the path.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal. NULL or an invalid subject denies access.
 * @param[in] index Resolved board index, or -1 to check global authority only.
 * @return One for global management or a delegated reader, zero otherwise.
 */
int vault_access_manage(const VaultCatalog *catalog, const Principal *p, int index);

/** @brief Check management, then the read ACL and grants along the path.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] index Resolved board index in this catalog.
 * @return Manager, reader or hidden, valid only for this request and lock.
 */
VaultBoardAccess vault_access_read(const VaultCatalog *catalog, const Principal *p, unsigned index);

/** @brief Check the board policy for a new upload.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] index Resolved board index in this catalog.
 * @param[in] access Prior decision under this lock for the same board and principal.
 * @return One for an eligible uploader. Hidden boards and menus always return zero.
 */
int vault_access_upload(const VaultCatalog *catalog, const Principal *p, unsigned index,
                        VaultBoardAccess access);

/** @brief Check delegation after an exact category lookup failed.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] name Borrowed, validated category name.
 * @return One for management at the nearest ancestor or globally, zero otherwise.
 */
int vault_access_missing(const VaultCatalog *catalog, const Principal *p, const char *name);

/** @brief Check management by name, including categories of old files.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] name Borrowed, validated category name.
 * @return One for management of the category or its fallback scope, zero otherwise.
 */
int vault_access_category(const VaultCatalog *catalog, const Principal *p, const char *name);

/** @brief Result of resolving one destination under the journal lock. */
typedef struct {
    const char *name; /**< NULL when hiding, "" for the root. */
    int index;        /**< -1 when no catalog lookup is needed. */
} VaultDestination;

/** @brief Resolve a target without granting permission.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] name Borrowed category, empty for root or NULL to hide. Must outlive dest.
 * @param[out] dest Caller storage. Use only on success under this lock.
 * @return Zero for a missing target in a configured catalog, one otherwise.
 */
int vault_resolve_destination(const VaultCatalog *catalog, const char *name,
                              VaultDestination *dest);

/** @brief Check a resolved upload target.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] dest Borrowed destination resolved under this lock.
 * @return One if no boards are configured or the target accepts uploads, else zero.
 */
int vault_access_destination(const VaultCatalog *catalog, const Principal *p,
                             const VaultDestination *dest);

/** @brief Check management of both categories and a writable target.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] source Borrowed, validated source category.
 * @param[in] target Borrowed, validated destination category. Must not be NULL.
 * @return One if allowed, else zero. Configured catalogs require an exact non-menu target.
 */
int vault_access_copy(const VaultCatalog *catalog, const Principal *p, const char *source,
                      const char *target);

/** @brief Check both management scopes for a category change.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] source Borrowed, validated source category.
 * @param[in] dest Borrowed destination resolved under this lock.
 * @return One if both are managed, else zero. Hiding requires only the source.
 */
int vault_access_pair(const VaultCatalog *catalog, const Principal *p, const char *source,
                      const VaultDestination *dest);

/** @brief Board policy needed for an existing record. */
typedef enum {
    VAULT_FILE_READ,  /**< Require visibility. */
    VAULT_FILE_UPLOAD /**< Require upload access. */
} VaultFileRequirement;

/** @brief Check a stored file or reservation, including old categories.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] name Borrowed, validated category name.
 * @param[in] requirement Read or upload policy for the existing record.
 * @return One if allowed, else zero. Missing configured categories require management.
 */
int vault_access_existing(const VaultCatalog *catalog, const Principal *p, const char *name,
                          VaultFileRequirement requirement);

/** @brief Check a property change after the operation gate.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] entry Borrowed, current file record.
 * @param[in] kind Validated property selector.
 * @return One for management or a permitted publisher edit of description or ASCII, else zero.
 */
int vault_access_property(const VaultCatalog *catalog, const Principal *p, const VaultEntry *entry,
                          VaultProperty kind);

/** @brief Check reclaim rights even when retrying cleanup.
 * @param[in] catalog Borrowed catalog under the journal lock.
 * @param[in] p Borrowed principal already checked for the operation.
 * @param[in] entry Borrowed, current file record.
 * @return One for management or an eligible publisher with read capability, else zero.
 */
int vault_access_reclaim(const VaultCatalog *catalog, const Principal *p, const VaultEntry *entry);

#endif
