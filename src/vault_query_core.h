#ifndef VAULT_QUERY_CORE_H
#define VAULT_QUERY_CORE_H
#include "vault_types.h"
/* Worker-owned, synchronous services. Resolve Principal through the trusted
 * IdentityProvider on EVERY request; clients must not supply capabilities.
 * Vault operations enforce current read/board/password/audit ACLs. No borrowed
 * result pointers, mutation, protocol strings or session/UI dependencies.
 * Inputs must not alias outputs. Failure clears the entire output. */
typedef struct {
    uint32_t cursor;
    const char *scope; /* NULL: all accessible; "": explicit root. */
    const char *pattern;
    int check_scope, news, date_valid, has_until;
    uint64_t since, until;
    VaultSearchField field;
} VaultQuery;
typedef struct {
    size_t count;
    uint32_t next;
    VaultEntry rows[VAULT_PAGE_ENTRIES];
    uint64_t downloads[VAULT_PAGE_ENTRIES];
} VaultQueryFiles;
typedef struct {
    size_t count;
    uint64_t bytes;
    uint32_t ids[BATCH_CAPACITY];
} VaultQueryMatch;
typedef struct {
    char name[VAULT_CATEGORY_BYTES + 1], display[VAULT_BOARD_DISPLAY_BYTES + 1];
} VaultQueryChild;
/* Keep the legacy whole-backend-page rule: seven already collected children
 * plus eight on the final page can produce fifteen, without losing its cursor. */
typedef struct {
    size_t count;
    uint32_t next;
    VaultQueryChild rows[VAULT_CHILD_PAGE_ENTRIES];
} VaultQueryChildren;
typedef struct {
    VaultEntry entry;
    char protocol[VAULT_PROTOCOL_BYTES + 1];
} VaultQueryDetail;
typedef struct {
    size_t count;
    uint32_t next;
    VaultBoard rows[VAULT_PAGE_ENTRIES];
} VaultQueryBoards;
typedef struct {
    size_t count;
    uint32_t next;
    VaultCategory rows[VAULT_PAGE_ENTRIES];
} VaultQueryCategories;
typedef struct {
    size_t count;
    uint32_t next;
    VaultEvent rows[VAULT_AUDIT_PAGE_ENTRIES];
} VaultQueryAudit;
VaultResult vault_query_files(Vault *, const Principal *, const VaultQuery *, VaultQueryFiles *);
VaultResult vault_query_match(Vault *, const Principal *, const char *, const char *,
                              VaultQueryMatch *);
VaultResult vault_query_children(Vault *, const Principal *, const char *, uint32_t,
                                 VaultQueryChildren *);
VaultResult vault_query_detail(Vault *, const Principal *, uint32_t, VaultQueryDetail *);
VaultResult vault_query_boards(Vault *, const Principal *, uint32_t, VaultQueryBoards *);
VaultResult vault_query_categories(Vault *, const Principal *, uint32_t, VaultQueryCategories *);
VaultResult vault_query_audit(Vault *, const Principal *, uint32_t, VaultQueryAudit *);
#endif
