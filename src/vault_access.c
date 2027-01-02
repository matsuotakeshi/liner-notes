#include "vault_access.h"

#include <string.h>

static int valid_subject(const Principal *p) {
    return p && vault_text_valid(p->subject, VAULT_PUBLISHER_BYTES, 0);
}

static int has_capabilities(const Principal *p, unsigned required) {
    return (p->capabilities & required) == required;
}

int vault_capable(const Principal *p, unsigned cap) {
    return valid_subject(p) && has_capabilities(p, cap);
}

int vault_access_or_manager(const Principal *p, unsigned required) {
    return valid_subject(p) &&
           (has_capabilities(p, required) || has_capabilities(p, CAP_VAULT_MANAGE));
}

static int is_board_sigop(const VaultCatalogBoard *board, const Principal *p) {
    return *board->sigop && !strcmp(board->sigop, p->subject);
}

/* For a resolved board only its own path can grant authority. Delegating a
 * SIGOP starts at the parent. With no parent (-1), only global managers qualify. */
int vault_access_manage(const VaultCatalog *catalog, const Principal *p, int index) {
    if (!valid_subject(p)) {
        return 0;
    }
    if (has_capabilities(p, CAP_VAULT_MANAGE)) {
        return 1;
    }
    if (!has_capabilities(p, CAP_VAULT_READ)) {
        return 0;
    }
    for (; index >= 0; index = vault_catalog_parent(catalog, (unsigned)index)) {
        if (is_board_sigop(&catalog->boards[index], p)) {
            return 1;
        }
    }
    return 0;
}

/* Check a non-manager's full read path. Grants use the stable catalog index,
 * never the sorted page position. */
static int vault_access_read_path(const VaultCatalog *catalog, const Principal *p, unsigned index) {
    const VaultCatalogBoard *board = &catalog->boards[index];
    for (;;) {
        if (!vault_acl_allows(&board->policy.read_acl, p) ||
            (board->revision && p->vault_grants[index + 1] != board->revision)) {
            return 0;
        }
        if (!*board->policy.name) {
            return 1;
        }
        int parent = vault_catalog_parent(catalog, index);
        if (parent < 0) {
            return 0;
        }
        index = (unsigned)parent;
        board = &catalog->boards[index];
    }
}

VaultBoardAccess vault_access_read(const VaultCatalog *catalog, const Principal *p,
                                   unsigned index) {
    if (vault_access_manage(catalog, p, (int)index)) {
        return VAULT_ACCESS_MANAGER;
    }
    return vault_access_read_path(catalog, p, index) ? VAULT_ACCESS_READER : VAULT_ACCESS_HIDDEN;
}

/* Direct uploads check the menu before delegation. A listing already knows
 * read access. Property edits may know only that the publisher is not a manager.
 * None of these board checks replaces the operation's capability gate. */
int vault_access_upload(const VaultCatalog *catalog, const Principal *p, unsigned index,
                        VaultBoardAccess access) {
    const VaultCatalogBoard *board = &catalog->boards[index];
    if (board->layout.menu || access == VAULT_ACCESS_HIDDEN) {
        return 0;
    }
    if (access == VAULT_ACCESS_MANAGER ||
        (access == VAULT_ACCESS_UNCHECKED && vault_access_manage(catalog, p, (int)index))) {
        return 1;
    }
    return vault_acl_allows(&board->policy.upload_acl, p) &&
           (access == VAULT_ACCESS_READER || vault_access_read_path(catalog, p, index));
}

/* Only a failed exact lookup may fall back to an ancestor for delegation.
 * This never resolves a destination for an upload or a copy. */
int vault_access_missing(const VaultCatalog *catalog, const Principal *p, const char *name) {
    int scope = catalog->board_count ? vault_catalog_ancestor(catalog, name) : -1;
    return vault_access_manage(catalog, p, scope);
}

/* The exact index must refer to this name under the current lock. */
static int manages_category(const VaultCatalog *catalog, const Principal *p, const char *name,
                            int index) {
    return index < 0 ? vault_access_missing(catalog, p, name)
                     : vault_access_manage(catalog, p, index);
}

int vault_access_category(const VaultCatalog *catalog, const Principal *p, const char *name) {
    return manages_category(catalog, p, name, vault_catalog_index(catalog, name));
}

/* Resolve once under the journal lock. Each caller determines when a missing
 * destination takes precedence over a missing or hidden source file. */
int vault_resolve_destination(const VaultCatalog *catalog, const char *name,
                              VaultDestination *dest) {
    dest->name = name;
    dest->index = -1;
    if (!name || !catalog->board_count) {
        return 1;
    }
    dest->index = vault_catalog_index(catalog, name);
    return dest->index >= 0;
}

/* Live uploads and copies require a writable, non-menu destination.
 * Administrative import and recategorization only require resolution here. */
static int accepts_upload(const VaultCatalog *catalog, const Principal *p,
                          const VaultDestination *dest, VaultBoardAccess access) {
    return !catalog->board_count ||
           (dest->index >= 0 && vault_access_upload(catalog, p, (unsigned)dest->index, access));
}

int vault_access_destination(const VaultCatalog *catalog, const Principal *p,
                             const VaultDestination *dest) {
    return accepts_upload(catalog, p, dest, VAULT_ACCESS_UNCHECKED);
}

/* The caller resolved the destination under this lock. Identical names
 * denote the same board. Without a catalog, only global management exists.
 * Hiding a file has no destination, so only its source needs a check. */
int vault_access_pair(const VaultCatalog *catalog, const Principal *p, const char *source,
                      const VaultDestination *dest) {
    if (!dest->name || !catalog->board_count) {
        return vault_access_category(catalog, p, source);
    }
    if (strcmp(source, dest->name) && !vault_access_category(catalog, p, source)) {
        return 0;
    }
    return dest->index >= 0 && vault_access_manage(catalog, p, dest->index);
}

/* Resolution alone is sufficient for administrative reclassification.
 * A copy publishes a new payload, so even managers cannot target a menu. */
int vault_access_copy(const VaultCatalog *catalog, const Principal *p, const char *source,
                      const char *target) {
    VaultDestination dest;
    return vault_resolve_destination(catalog, target, &dest) &&
           vault_access_pair(catalog, p, source, &dest) &&
           accepts_upload(catalog, p, &dest, VAULT_ACCESS_MANAGER);
}

/* A file or reservation can predate its board catalog. For this existing
 * record only, a missing name can fall under delegated management. Never
 * apply that exception to a new upload or copy. The stored name is non-NULL. */
int vault_access_existing(const VaultCatalog *catalog, const Principal *p, const char *name,
                          VaultFileRequirement requirement) {
    VaultDestination dest;
    if (!vault_resolve_destination(catalog, name, &dest)) {
        return vault_access_missing(catalog, p, name);
    }
    if (requirement == VAULT_FILE_UPLOAD) {
        return vault_access_destination(catalog, p, &dest);
    }
    return dest.index < 0 ||
           vault_access_read(catalog, p, (unsigned)dest.index) != VAULT_ACCESS_HIDDEN;
}

typedef enum { CHANGE_DESCRIPTION, CHANGE_ASCII, RECLAIM_FILE } PublisherChange;

/* Check management once before considering the publisher exception. A
 * missing category in a configured catalog has no publisher fallback.
 * Reclaim checks read capability here because its outer gate checks upload. */
static int manager_or_publisher(const VaultCatalog *catalog, const Principal *p,
                                const VaultEntry *entry, PublisherChange change) {
    int index = vault_catalog_index(catalog, entry->category);
    if (manages_category(catalog, p, entry->category, index)) {
        return 1;
    }
    if (change == RECLAIM_FILE && !vault_capable(p, CAP_VAULT_READ)) {
        return 0;
    }
    if (strcmp(entry->publisher, p->subject)) {
        return 0;
    }
    if (index < 0) {
        return !catalog->board_count;
    }
    /* Only ASCII checks the upload ACL before the read path. */
    unsigned board = (unsigned)index;
    if (change == CHANGE_ASCII) {
        return vault_access_upload(catalog, p, board, VAULT_ACCESS_NOT_MANAGER);
    }
    return vault_access_read_path(catalog, p, board) &&
           vault_access_upload(catalog, p, board, VAULT_ACCESS_READER);
}

int vault_access_property(const VaultCatalog *catalog, const Principal *p, const VaultEntry *entry,
                          VaultProperty kind) {
    if (kind == VAULT_EDIT_DESCRIPTION) {
        return manager_or_publisher(catalog, p, entry, CHANGE_DESCRIPTION);
    }
    if (kind == VAULT_EDIT_ASCII) {
        return manager_or_publisher(catalog, p, entry, CHANGE_ASCII);
    }
    return vault_access_category(catalog, p, entry->category);
}

int vault_access_reclaim(const VaultCatalog *catalog, const Principal *p, const VaultEntry *entry) {
    return manager_or_publisher(catalog, p, entry, RECLAIM_FILE);
}
