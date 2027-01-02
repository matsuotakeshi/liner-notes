#ifndef LINER_VAULT_DISK_USAGE_H
#define LINER_VAULT_DISK_USAGE_H

/** @file
 * @brief Measure quota inputs while the caller holds the vault index lock.
 * The caller retains the validated root and all index entries.
 */
#include "vault_policy.h"

/** @brief Measure both payload names, including unindexed files, under the index lock.
 * @param[in] root Borrowed, validated root directory.
 * @param[in] last Last journal ID, the lower bound for the highest file number.
 * @param[out] out Caller-owned totals, replaced only after a complete scan and close.
 * @return VAULT_OK on success. VAULT_STORAGE on directory, measurement, ID or size error.
 */
VaultResult vault_disk_usage(const char *root, uint32_t last, VaultUsage *out);

/** @brief Account for one active reservation after scanning the directory.
 * @param[in] root Validated vault root.
 * @param[in] id File number of the active reservation.
 * @param[in] reserved Total reserved byte count.
 * @param[in,out] usage Both names are already counted here. Only add any shortfall.
 * @return VAULT_OK on success. VAULT_STORAGE leaves the running total unchanged.
 */
VaultResult vault_disk_reservation(const char *root, uint32_t id, uint32_t reserved,
                                   VaultUsage *usage);

#endif
