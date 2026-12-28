#ifndef LINER_VAULT_LOOKUP_H
#define LINER_VAULT_LOOKUP_H

/** @file
 * @brief Common file lookup steps for readers and mutators.
 *
 * These checks select an index state only. The caller must apply the
 * operation's capability, board and ownership rules before returning data.
 */
#include "vault_index.h"
#include "vault_policy.h"

/* Apply the operation's capability check before reporting an invalid ID.
 * Only success hands the caller a locked index for board and owner checks. */
static inline VaultResult vault_lookup_begin(Vault *v, uint32_t id, int permitted, int *fd) {
    if (!permitted) {
        return VAULT_DENIED;
    }
    if (!vault_file_id_valid(id)) {
        return VAULT_INVALID;
    }
    return vault_index_begin(v, fd);
}

/* Only for lookups under the index lock. A slot can represent a gap, an
 * upload or a published entry. Check the required state before using it.
 * The borrow expires on another file lookup, guard callback, write or unlock. */
static inline const VaultFileState *vault_lookup_slot(Vault *v, uint32_t id) {
    return id && id <= v->last ? vault_index_file(v, id) : NULL;
}

/* Keep hidden and reclaimed entries for callers that need them. */
static inline const VaultFileState *vault_lookup_indexed(Vault *v, uint32_t id) {
    const VaultFileState *file = vault_lookup_slot(v, id);
    return file && file->entry.id ? file : NULL;
}

/* Published entries still require a category access check. */
static inline const VaultFileState *vault_lookup_published(Vault *v, uint32_t id) {
    const VaultFileState *file = vault_lookup_indexed(v, id);
    return file && !file->hidden ? file : NULL;
}

#endif
