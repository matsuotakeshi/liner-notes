/**
 * @file vault_paths.h
 * @brief Internal vault disk names shared by allocation, recovery and publication.
 */
#ifndef LINER_VAULT_PATHS_H
#define LINER_VAULT_PATHS_H

#include "decimal_input.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/** @brief Vault path construction bounds. */
enum {
    VAULT_ROOT_CAPACITY = 3500, /**< Maximum root storage including the terminator. */
    VAULT_PATH_CAPACITY = 4096, /**< Complete path buffer including the terminator. */
    VAULT_PAYLOAD_DIGITS = 8    /**< Minimum decimal width of a numbered file. */
};
#define VAULT_INDEX_NAME "index.dat" /**< Vault index basename. */
#define VAULT_BIN_SUFFIX ".bin"      /**< Final name extension. */
#define VAULT_PART_SUFFIX ".part"    /**< Partial upload extension. */

/** @brief File names that can coexist until upload publication completes. */
typedef enum {
    VAULT_BIN, /**< Numbered final name, possibly awaiting journal publication. */
    VAULT_PART /**< Partial upload name. */
} VaultPayloadKind;

/** @brief Build the vault index path.
 * @param[in] root Validated, borrowed vault root.
 * @param[out] out Caller buffer of VAULT_PATH_CAPACITY bytes. Use only on success.
 * @return Nonzero if the complete path fits, zero on truncation or formatting failure.
 */
static inline int vault_index_path(const char *root, char out[VAULT_PATH_CAPACITY]) {
    int n = snprintf(out, VAULT_PATH_CAPACITY, "%s/" VAULT_INDEX_NAME, root);
    return n > 0 && n < VAULT_PATH_CAPACITY;
}

/** @brief Build a numbered payload path with a minimum of eight decimal digits.
 * @param[in] root Borrowed, validated directory.
 * @param[in] id Nonzero file number. Allocation enforces the site limit separately.
 * @param[in] kind Final or partial payload name.
 * @param[out] out Caller buffer of VAULT_PATH_CAPACITY bytes. Use only on success.
 * @return Nonzero on success, zero for invalid input, truncation or formatting failure.
 */
static inline int vault_payload_path(const char *root, uint32_t id, VaultPayloadKind kind,
                                     char out[VAULT_PATH_CAPACITY]) {
    if (!id || (kind != VAULT_BIN && kind != VAULT_PART)) {
        return 0;
    }
    const char *suffix = kind == VAULT_PART ? VAULT_PART_SUFFIX : VAULT_BIN_SUFFIX;
    int n = snprintf(out, VAULT_PATH_CAPACITY, "%s/%0*" PRIu32 "%s", root, VAULT_PAYLOAD_DIGITS, id,
                     suffix);
    return n > 0 && n < VAULT_PATH_CAPACITY;
}

/** @brief Recognize a canonical disk name independently of allocation policy.
 * @param[in] name Borrowed directory entry name without the root.
 * @param[out] number Parsed ID, including zero or IDs beyond the quota, on success only.
 * @param[out] kind Matching payload suffix on success only.
 * @return Nonzero on a complete match. The allocator must still reject invalid IDs.
 */
static inline int vault_parse_payload(const char *name, uint32_t *number, VaultPayloadKind *kind) {
    uint32_t value;
    const char *suffix = decimal_prefix(name, 0, UINT32_MAX, &value);
    if (!suffix) {
        return 0;
    }
    size_t digits = (size_t)(suffix - name);
    if (digits < VAULT_PAYLOAD_DIGITS || (digits > VAULT_PAYLOAD_DIGITS && name[0] == '0')) {
        return 0;
    }
    if (!strcmp(suffix, VAULT_BIN_SUFFIX)) {
        *kind = VAULT_BIN;
    } else if (!strcmp(suffix, VAULT_PART_SUFFIX)) {
        *kind = VAULT_PART;
    } else {
        return 0;
    }
    *number = value;
    return 1;
}

#endif
