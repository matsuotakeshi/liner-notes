#ifndef LINER_VAULT_CATALOG_H
#define LINER_VAULT_CATALOG_H

/** @file
 * @brief Private, in-memory board index rebuilt from the vault journal.
 *
 * The caller owns a zero-initialized catalog and holds the index lock.
 * This module does not authorize requests, open files or store session grants.
 */
#include "vault_policy.h"
#include "vault_record.h"

enum { VAULT_CATALOG_CAPACITY = 1024 };
typedef struct {
    VaultPolicy policy;
    int parent; /* Earlier catalog index, rebuilt on replay. Only the root has no parent. */
    char display[VAULT_BOARD_DISPLAY_BYTES + 1];
    char info[VAULT_GUIDE_BYTES + 1];
    char sigop[VAULT_BOARD_SIGOP_BYTES + 1];
    char password[VAULT_BOARD_PASSWORD_BYTES + 1];
    uint32_t revision;
    VaultBoardLayout layout;
} VaultCatalogBoard;

typedef struct {
    VaultCatalogBoard boards[VAULT_CATALOG_CAPACITY];
    unsigned board_count;
    /* Sorted by exact name, independent of display order and password grant IDs. */
    unsigned boards_by_name[VAULT_CATALOG_CAPACITY];
    /* Derived under the index lock. Never store visibility or upload decisions here. */
    unsigned sorted_boards[VAULT_CATALOG_CAPACITY];
    int board_order_valid;
    VaultGuideReader guide;
} VaultCatalog;

typedef struct {
    VaultPolicy policy;
    int index;          /* Negative for insertion. */
    unsigned insert_at; /* Used only for a new name. */
    int parent;
} VaultPolicyTarget;

/* All indices are zero-based and stable. A negative value means absent. */
int vault_catalog_index(const VaultCatalog *v, const char *name);
/** Pass a resolved index below board_count. The root has no parent. */
int vault_catalog_parent(const VaultCatalog *v, unsigned index);
/** Nearest registered ancestor, excluding the supplied name itself. */
int vault_catalog_ancestor(const VaultCatalog *v, const char *name);

/** Check the serialized policy before accepting a request or replaying an event. */
int vault_catalog_target(const VaultCatalog *v, const char *text, VaultPolicyTarget *target);
int vault_catalog_apply_policy(VaultCatalog *v, const char *text);
/** Apply a named policy (B, ID zero) or metadata on an existing board (ID 1..count).
 * Caller supplies a zeroed event with its action and sequence, enforces guide
 * sequencing and stops replay on failure. Ignore event on failure. */
int vault_catalog_apply_event(VaultCatalog *v, const unsigned char row[VAULT_RECORD_BYTES],
                              VaultEvent *event);
/** Borrow the ordered indices until the next catalog change. */
const unsigned *vault_catalog_order(VaultCatalog *v);

#endif
