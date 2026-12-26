#include "vault_board_view.h"
#include "vault_access.h"
#include <string.h>

/* The list and the detail view share only these fields. The unnamed board
 * exists before the first board policy is stored. Both callers clear out first. */
static void board_summary(const VaultCatalogBoard *board, VaultBoard *out) {
    if (!board) {
        strcpy(out->read, "member");
        strcpy(out->upload, "member");
        return;
    }
    strcpy(out->name, board->policy.name);
    strcpy(out->read, board->policy.read);
    strcpy(out->upload, board->policy.upload);
    strcpy(out->display, board->display);
}

/* Under the journal lock, reveal a missing name in a configured catalog
 * only to its managers. Never return an ancestor's details for that name. */
VaultResult vault_board_detail(const VaultCatalog *catalog, const Principal *p, const char *name,
                               VaultBoard *out) {
    int index = vault_catalog_index(catalog, name);
    memset(out, 0, sizeof(*out));
    if (index < 0) {
        if (!catalog->board_count && !*name) {
            board_summary(NULL, out);
            return VAULT_OK;
        }
        int visible = !catalog->board_count || vault_access_missing(catalog, p, name);
        return visible ? VAULT_NOT_FOUND : VAULT_DENIED;
    }
    VaultBoardAccess access = vault_access_read(catalog, p, (unsigned)index);
    if (access == VAULT_ACCESS_HIDDEN) {
        return VAULT_DENIED;
    }
    const VaultCatalogBoard *board = &catalog->boards[index];
    board_summary(board, out);
    strcpy(out->info, board->info);
    strcpy(out->sigop, board->sigop);
    out->can_manage = access == VAULT_ACCESS_MANAGER;
    out->menu = board->layout.menu;
    out->order = board->layout.order;
    out->keep = board->layout.keep;
    out->locked = board->revision != 0;
    return VAULT_OK;
}

/* The cursor counts sorted positions, including hidden boards. Only the
 * order is cached. Recheck grants and upload eligibility for this reader. */
size_t vault_board_page(VaultCatalog *catalog, const Principal *p, uint32_t cursor,
                        VaultBoard out[VAULT_PAGE_ENTRIES], uint32_t *next) {
    *next = 0;
    if (!catalog->board_count) {
        if (cursor) {
            return 0;
        }
        memset(out, 0, sizeof(*out));
        board_summary(NULL, out);
        out->can_upload = vault_capable(p, CAP_VAULT_UPLOAD);
        return 1;
    }

    const unsigned *order = vault_catalog_order(catalog);
    unsigned position = cursor ? cursor - 1 : 0;
    size_t count = 0;
    while (position < catalog->board_count && count < VAULT_PAGE_ENTRIES) {
        unsigned index = order[position++];
        VaultBoardAccess access = vault_access_read(catalog, p, index);
        if (access == VAULT_ACCESS_HIDDEN) {
            continue;
        }
        VaultBoard *row = &out[count++];
        memset(row, 0, sizeof(*row));
        board_summary(&catalog->boards[index], row);
        row->can_upload =
            vault_capable(p, CAP_VAULT_UPLOAD) && vault_access_upload(catalog, p, index, access);
    }
    if (position < catalog->board_count) {
        *next = position + 1;
    }
    return count;
}
