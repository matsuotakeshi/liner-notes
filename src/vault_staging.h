#ifndef LINER_VAULT_STAGING_H
#define LINER_VAULT_STAGING_H

/** @file
 * @brief Prepare numbered files for a later journal entry.
 *
 * The caller owns the index lock, validates IDs and ranges, and checks policy.
 * Use stable metadata, not a borrowed index cell that a live guard may evict.
 * No function here publishes an entry or changes a reservation.
 */
#include "vault_paths.h"
#include "vault_payload.h"

typedef enum { PAYLOAD_IMPORT, PAYLOAD_COPY } VaultPayloadOperation;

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

/** Write or retry a checked block under an active reservation. Borrow the bytes
 * and live guard. Update received only after both syncs, even for an exact retry.
 * A partial file may be longer after a failed write or sync. */
VaultResult vault_stage_block(const char *root, const VaultPayloadGuard *guard, uint32_t id,
                              uint32_t reserved, uint32_t offset, const unsigned char *bytes,
                              size_t count, uint32_t *received);

/** Recheck and stage a complete upload. On failure keep the reservation retryable.
 * The final name may already exist, with or without the partial name. */
VaultResult vault_stage_upload(const char *root, uint32_t id, const VaultEntry *upload);

/** Remove a regular numbered file, then sync the directory even if already absent.
 * A failed probe or removal stops before sync. The caller selects the safe name. */
VaultResult vault_remove_synced(const char *root, uint32_t id, VaultPayloadKind kind);

#endif
