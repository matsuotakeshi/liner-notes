#ifndef LINER_VAULT_PAYLOAD_H
#define LINER_VAULT_PAYLOAD_H

/** @file
 * @brief Stream and verify vault bytes without accessing the index.
 *
 * Borrow all descriptors at their current offsets. The caller holds the lock,
 * owns the entries and handles sync, close and cleanup even on partial writes.
 * Copy and restore borrow a live guard, never a cached authorization decision.
 */
#include "vault_types.h"

typedef struct {
    int (*check)(void *);
    void *context;
} VaultPayloadGuard;

/** Consult the latest callback. An unset callback permits local maintenance. */
static inline int vault_guard_allows(const VaultPayloadGuard *guard) {
    return !guard->check || guard->check(guard->context);
}

/** Write exactly size bytes. Use the digest only on success and after sync. */
int vault_payload_import(int source, int target, uint32_t size, unsigned char sum[32]);
/** Copy a complete source. Return zero on guard, length, I/O or digest failure. */
int vault_payload_copy(const VaultPayloadGuard *guard, int source, int target,
                       const VaultEntry *entry);
/** Verify a hidden file through EOF before restoring it. Any failure is VAULT_STORAGE. */
VaultResult vault_payload_restore(const VaultPayloadGuard *guard, int source, uint32_t size,
                                  const unsigned char expected[32]);
/** The caller has checked the upload length. Return VAULT_INVALID for a digest
 * mismatch and VAULT_STORAGE for a failed read or digest calculation. */
VaultResult vault_payload_upload(int source, const VaultEntry *upload);

#endif
