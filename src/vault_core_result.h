#ifndef LINER_VAULT_CORE_RESULT_H
#define LINER_VAULT_CORE_RESULT_H

#include "vault.h"
#include <string.h>

/** Validate context only. Each operation still checks its own capabilities and board grants. */
static inline VaultResult vault_core_context(const Vault *v, const Principal *p) {
    if (!v) {
        return VAULT_STORAGE;
    }
    return p ? VAULT_OK : VAULT_DENIED;
}

/** Missing output takes precedence over context errors. Clear stale data even on refusal. */
static inline VaultResult vault_core_begin(const Vault *v, const Principal *p, void *out,
                                           size_t size) {
    if (!out) {
        return VAULT_INVALID;
    }
    memset(out, 0, size);
    return vault_core_context(v, p);
}

/** Do not expose a partially populated result when a later lookup or permission check fails. */
static inline VaultResult vault_core_finish(VaultResult result, void *out, size_t size) {
    if (result != VAULT_OK) {
        memset(out, 0, size);
    }
    return result;
}

#endif
