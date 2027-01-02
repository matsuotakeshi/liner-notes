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

/** @brief Live authorization binding borrowed for one payload operation. */
typedef struct {
    int (*check)(void *); /**< Optional callback returning nonzero while permitted. */
    void *context;        /**< Borrowed callback argument. */
} VaultPayloadGuard;

/** @brief Evaluate the current operation guard.
 * @param[in] guard Borrowed binding, including an optional callback.
 * @return Nonzero if allowed or if no callback is installed for local maintenance.
 */
static inline int vault_guard_allows(const VaultPayloadGuard *guard) {
    return !guard->check || guard->check(guard->context);
}

/** @brief Seek and read through the requested range or the known end.
 * @param[in] fd Borrowed payload descriptor, repositioned even for an empty range.
 * @param[in] size Previously measured length in bytes.
 * @param[in] offset First byte to read, at most size.
 * @param[out] out Caller buffer for limit bytes. May contain a prefix after an I/O error.
 * @param[in] limit Maximum bytes to read, at most VAULT_BLOCK.
 * @param[out] count Bytes read, unchanged on failure.
 * @return VAULT_OK on success, VAULT_INVALID for a gap or excessive limit,
 * or VAULT_STORAGE on seek failure, read error or premature EOF.
 */
VaultResult vault_payload_read(int fd, uint32_t size, uint32_t offset, unsigned char *out,
                               size_t limit, size_t *count);

/** @brief Compare the overlap before checking the guard and appending the suffix.
 * @param[in] guard Live callback binding, consulted even on an exact retry.
 * @param[in] fd Borrowed read/write descriptor. The caller syncs before reporting progress.
 * @param[in] size Measured partial length in bytes.
 * @param[in] offset Start of the block inside the checked reservation.
 * @param[in] bytes Borrowed block to compare and append.
 * @param[in] count Block size in bytes, at most VAULT_BLOCK.
 * @return VAULT_OK for matching data and a complete write. VAULT_INVALID for an
 * invalid range or mismatch, VAULT_DENIED on revocation, VAULT_STORAGE on I/O
 * failure. A failed write may leave a longer partial file.
 */
VaultResult vault_payload_resume(const VaultPayloadGuard *guard, int fd, uint32_t size,
                                 uint32_t offset, const unsigned char *bytes, size_t count);

/** @brief Write a complete source to a new file and compute its digest.
 * @param[in] source Borrowed descriptor at the first byte.
 * @param[in] target Borrowed destination. Caller syncs it or cleans up a partial write.
 * @param[in] size Expected source length in bytes.
 * @param[out] sum SHA-256 digest, usable only after success and sync.
 * @return Nonzero on success, zero on length, I/O or digest failure.
 */
int vault_payload_import(int source, int target, uint32_t size, unsigned char sum[32]);
/** @brief Copy and verify an existing payload through EOF.
 * @param[in] guard Borrowed live guard checked before each data block.
 * @param[in] source Borrowed descriptor at the first byte.
 * @param[in] target Borrowed new destination. Caller handles sync and failed copies.
 * @param[in] entry Stable source length and digest for the duration of the copy.
 * @return Nonzero on success, zero on guard, length, I/O or digest failure.
 */
int vault_payload_copy(const VaultPayloadGuard *guard, int source, int target,
                       const VaultEntry *entry);
/** @brief Verify a hidden file through EOF before restoring it.
 * @param[in] guard Borrowed live guard checked before each data block.
 * @param[in] source Borrowed descriptor at the first byte.
 * @param[in] size Expected length in bytes.
 * @param[in] expected Expected SHA-256 digest.
 * @return VAULT_OK on an exact match, VAULT_STORAGE on any failure including denial.
 */
VaultResult vault_payload_restore(const VaultPayloadGuard *guard, int source, uint32_t size,
                                  const unsigned char expected[32]);
/** @brief Verify the declared bytes after the caller has checked the full file length.
 * @param[in] source Borrowed descriptor at the first byte. No extra EOF probe.
 * @param[in] upload Stable reservation metadata with the expected size and digest.
 * @return VAULT_OK on a match, VAULT_INVALID on a digest mismatch,
 * VAULT_STORAGE on a read or digest calculation failure.
 */
VaultResult vault_payload_upload(int source, const VaultEntry *upload);

#endif
