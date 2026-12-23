#ifndef LINER_VAULT_DISK_USAGE_H
#define LINER_VAULT_DISK_USAGE_H

/** @file
 * @brief Measure quota inputs while the caller holds the vault index lock.
 * The caller retains the validated root and all index entries.
 */
#include "vault_policy.h"

/** Start with the last journal ID and measure all numbered files. Only
 * success replaces out. An invalid numbered file is a storage error. */
VaultResult vault_disk_usage(const char *root, uint32_t last, VaultUsage *out);

/** Account for one active reservation after the directory scan. Both names
 * are already counted in usage. On error leave the running total unchanged. */
VaultResult vault_disk_reservation(const char *root, uint32_t id, uint32_t reserved,
                                   VaultUsage *usage);

#endif
