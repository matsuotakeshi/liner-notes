#include "vault_access.h"

#include <string.h>

int vault_capable(const Principal *p, unsigned cap) {
    return p && vault_text_valid(p->subject, VAULT_PUBLISHER_BYTES, 0) &&
           (p->capabilities & cap) == cap;
}

static int is_board_sigop(const VaultCatalogBoard *board, const Principal *p) {
    return *board->sigop && !strcmp(board->sigop, p->subject);
}

/* For a resolved board only its own path can grant authority. Delegating a
 * SIGOP starts at the parent. With no parent (-1), only global managers qualify. */
int vault_access_manage(const VaultCatalog *catalog, const Principal *p, int index) {
    if (vault_capable(p, CAP_VAULT_MANAGE)) {
        return 1;
    }
    if (!vault_capable(p, CAP_VAULT_READ)) {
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
int vault_access_read_path(const VaultCatalog *catalog, const Principal *p, unsigned index) {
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
