#ifndef LINER_VAULT_STAGING_H
#define LINER_VAULT_STAGING_H

/** @file
 * @brief Prepare numbered files for a later journal entry.
 *
 * The caller owns the index lock, validates IDs and ranges, and checks policy.
 * Use stable metadata, not a borrowed index cell that a live guard may evict.
 * No function here publishes an entry or changes a reservation.
 */
#include "vault_payload.h"

/** @brief How to verify a new payload before journal publication. */
typedef enum {
    PAYLOAD_IMPORT, /**< Compute a new digest. */
    PAYLOAD_COPY    /**< Check the digest of the original. */
} VaultPayloadOperation;

/**
 * @brief Stage an exclusive import or copy. Borrow the source and live guard.
 * @param root Validated vault root.
 * @param guard Live authorization callback for copies.
 * @param operation Import computes the digest. Copy verifies the original.
 * @param source Open descriptor at the start of the data. Never closed here.
 * @param[in,out] entry Assigned ID and size. Only a successful import updates the digest.
 * @return VAULT_OK transfers responsibility for the synced file to the caller.
 *         On failure attempt to remove only a target created by this call.
 */
VaultResult vault_stage_new(const char *root, const VaultPayloadGuard *guard,
                            VaultPayloadOperation operation, int source, VaultEntry *entry);

/** @brief Write or retry a validated block under an active reservation.
 * @param[in] root Validated vault directory.
 * @param[in] guard Borrowed live guard for the write.
 * @param[in] id Reserved file number.
 * @param[in] reserved Total reserved length in bytes.
 * @param[in] offset Checked start within the reservation.
 * @param[in] bytes Borrowed block data.
 * @param[in] count Validated byte count within the reservation.
 * @param[out] received New length after file and directory sync. Unchanged on failure.
 * @return VAULT_OK after both syncs even on an exact retry. Open or resume
 * errors propagate. A failed write or sync can leave a longer partial file.
 */
VaultResult vault_stage_block(const char *root, const VaultPayloadGuard *guard, uint32_t id,
                              uint32_t reserved, uint32_t offset, const unsigned char *bytes,
                              size_t count, uint32_t *received);

/** @brief Recheck and stage an upload without replacing an existing final file.
 * @param[in] root Validated vault directory.
 * @param[in] id Reserved file number.
 * @param[in] upload Stable reservation metadata for size and digest verification.
 * @return VAULT_OK on successful staging. On failure keep the reservation
 * retryable. The final name may already exist with or without the partial name.
 */
VaultResult vault_stage_upload(const char *root, uint32_t id, const VaultEntry *upload);

/** @brief Remove the numbered file and sync even on an absent-file retry.
 * @param[in] root Validated vault directory.
 * @param[in] id Recorded deletion or file known not to have been published.
 * @return VAULT_OK on successful removal and sync, otherwise VAULT_STORAGE.
 */
VaultResult vault_discard_file(const char *root, uint32_t id);

/** @brief Remove the partial name before the numbered file.
 * @param[in] root Validated vault directory.
 * @param[in] id File number under an active reservation.
 * @return VAULT_OK only after both names are absent and the directory is synced.
 * VAULT_STORAGE on failure. Retry under the reservation.
 */
VaultResult vault_discard_upload(const char *root, uint32_t id);

#endif
