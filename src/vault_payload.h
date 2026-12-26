#ifndef LINER_VAULT_PAYLOAD_H
#define LINER_VAULT_PAYLOAD_H

/** @file
 * @brief Stream and verify vault bytes without accessing the index.
 *
 * Block operations seek. Digest operations start at the current offset.
 * The caller holds the lock, owns the entries and descriptors and handles
 * sync, close and cleanup even on partial writes. Copy, restore and resume
 * borrow a live guard, never a cached authorization decision.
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

/** Seek and read up to limit bytes from a borrowed payload of known size.
 * Reject a gap or limit above VAULT_BLOCK. Set count only after a complete
 * read of the requested range or the shorter range ending at the known EOF.
 */
VaultResult vault_payload_read(int fd, uint32_t size, uint32_t offset, unsigned char *out,
                               size_t limit, size_t *count);

/** Resume within a checked reservation. Size is the measured partial length.
 * Match the existing bytes before checking the live guard, even on a full retry.
 * Only append the suffix. A failed write can leave a prefix on disk.
 * The caller syncs and reports progress only after success.
 */
VaultResult vault_payload_resume(const VaultPayloadGuard *guard, int fd, uint32_t size,
                                 uint32_t offset, const unsigned char *bytes, size_t count);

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
