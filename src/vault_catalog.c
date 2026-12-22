#include "vault_catalog.h"
#include <string.h>

/* Return the stable catalog index. Only an insertion needs the position of
 * a missing name in the secondary index. The caller holds the journal lock. */
static int board_lookup(const VaultCatalog *v, const char *name, unsigned *insert_at) {
    unsigned first = 0, end = v->board_count;
    while (first < end) {
        unsigned mid = first + (end - first) / 2;
        unsigned index = v->boards_by_name[mid];
        int order = strcmp(v->boards[index].policy.name, name);
        if (!order) {
            return (int)index;
        }
        if (order < 0) {
            first = mid + 1;
        } else {
            end = mid;
        }
    }
    if (insert_at) {
        *insert_at = first;
    }
    return -1;
}

int vault_catalog_index(const VaultCatalog *v, const char *name) {
    return board_lookup(v, name, NULL);
}

/* Trim one validated component, including the transition to the root "". */
static void board_parent(char *name) {
    char *slash = strrchr(name, '/');
    if (slash) {
        *slash = 0;
    } else {
        *name = 0;
    }
}

/* Parents must be registered first. Catalog order is stable across updates
 * and independent of menu order. Never cache an access decision here. */
int vault_catalog_target(const VaultCatalog *v, const char *text, VaultPolicyTarget *target) {
    if (!vault_policy_parse(text, &target->policy)) {
        return 0;
    }
    const char *name = target->policy.name;
    target->parent = -1;
    if (*name) {
        char parent[VAULT_CATEGORY_BYTES + 1];
        strcpy(parent, name);
        board_parent(parent);
        target->parent = vault_catalog_index(v, parent);
        if (target->parent < 0) {
            return 0;
        }
    }
    target->index = board_lookup(v, name, &target->insert_at);
    return target->index >= 0 || v->board_count < VAULT_CATALOG_CAPACITY;
}

int vault_catalog_parent(const VaultCatalog *v, unsigned index) {
    const VaultCatalogBoard *board = &v->boards[index];
    if (!*board->policy.name || board->parent < 0 || (unsigned)board->parent >= index) {
        return -1;
    }
    return board->parent;
}

/* An unregistered file category can be several levels below a delegation.
 * Find the closest catalog ancestor without treating a prefix as a path.
 * This is a scope lookup only. It must never resolve an upload destination. */
int vault_catalog_ancestor(const VaultCatalog *v, const char *name) {
    char parent[VAULT_CATEGORY_BYTES + 1];
    size_t size = strlen(name);
    if (size >= sizeof(parent)) {
        return -1;
    }
    memcpy(parent, name, size + 1);
    while (*parent) {
        board_parent(parent);
        int index = vault_catalog_index(v, parent);
        if (index >= 0) {
            return index;
        }
    }
    return -1;
}

int vault_catalog_apply_policy(VaultCatalog *v, const char *text) {
    VaultPolicyTarget target;
    if (!vault_catalog_target(v, text, &target)) {
        return 0;
    }
    if (target.index < 0) {
        unsigned *names = v->boards_by_name;
        unsigned pos = target.insert_at;
        if (pos < v->board_count) {
            memmove(names + pos + 1, names + pos, (v->board_count - pos) * sizeof(*names));
        }
        names[pos] = v->board_count;
        target.index = (int)v->board_count++;
        v->board_order_valid = 0;
    }
    /* B events change rules only. Metadata and password revisions have their own events. */
    VaultCatalogBoard *board = &v->boards[target.index];
    board->policy = target.policy;
    board->parent = target.parent;
    return 1;
}

int vault_catalog_apply_event(VaultCatalog *v, const unsigned char row[VAULT_RECORD_BYTES],
                              VaultEvent *event) {
    VaultBoardLayout layout = {0};
    if (!vault_record_read_board_event(row, event, v->board_count, &layout)) {
        return 0;
    }
    VaultCatalogBoard *board = &v->boards[event->file - 1];
    const char *value = event->after;
    switch (event->action) {
    case 'n':
        strcpy(board->display, value);
        return 1;
    case 'o':
        strcpy(board->sigop, value);
        return 1;
    case 'p':
        strcpy(board->password, value);
        board->revision = *value ? event->sequence : 0;
        return 1;
    case 'v':
        if (board->layout.order != layout.order) {
            v->board_order_valid = 0;
        }
        board->layout = layout;
        return 1;
    case 'i':
    case 'j':
    case 'k':
        return vault_guide_read(&v->guide, event, board->info);
    default:
        return 0;
    }
}

/* Borrow while locked. Both live changes and replay invalidate the order on
 * additions or priority edits. Start from catalog order to keep ties stable. */
const unsigned *vault_catalog_order(VaultCatalog *v) {
    unsigned *order = v->sorted_boards;
    if (v->board_order_valid) {
        return order;
    }
    for (unsigned i = 0; i < v->board_count; i++) {
        unsigned j = i;
        while (j && v->boards[order[j - 1]].layout.order > v->boards[i].layout.order) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
    v->board_order_valid = 1;
    return order;
}
