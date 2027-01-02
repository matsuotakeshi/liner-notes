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

/** @brief Assemble a complete vault path without exposing a truncated name.
 * @param[in] root Borrowed directory, separate from the destination.
 * @param[in] tail Borrowed internal basename with a leading slash.
 * @param[out] out Caller buffer of VAULT_PATH_CAPACITY bytes, unchanged on failure.
 * @return Nonzero if the path and its terminator fit.
 */
static inline int vault_join_path(const char *root, const char *tail,
                                  char out[VAULT_PATH_CAPACITY]) {
    size_t prefix = strlen(root);
    size_t suffix = strlen(tail);
    if (prefix >= VAULT_PATH_CAPACITY || suffix >= VAULT_PATH_CAPACITY - prefix) {
        return 0;
    }
    memcpy(out, root, prefix);
    memcpy(out + prefix, tail, suffix + 1);
    return 1;
}

/** @brief Build the vault index path.
 * @param[in] root Validated, borrowed vault root.
 * @param[out] out Caller buffer of VAULT_PATH_CAPACITY bytes. Use only on success.
 * @return Nonzero on success, zero without writing if the path is too long.
 */
static inline int vault_index_path(const char *root, char out[VAULT_PATH_CAPACITY]) {
    return vault_join_path(root, "/" VAULT_INDEX_NAME, out);
}

/** @brief Build a numbered payload path with a minimum of eight decimal digits.
 * @param[in] root Borrowed, validated directory.
 * @param[in] id Nonzero file number. Allocation enforces the site limit separately.
 * @param[in] kind Final or partial payload name.
 * @param[out] out Caller buffer of VAULT_PATH_CAPACITY bytes. Use only on success.
 * @return Nonzero on success, zero without writing on invalid input or insufficient space.
 */
static inline int vault_payload_path(const char *root, uint32_t id, VaultPayloadKind kind,
                                     char out[VAULT_PATH_CAPACITY]) {
    if (!id || (kind != VAULT_BIN && kind != VAULT_PART)) {
        return 0;
    }
    const char *suffix = kind == VAULT_PART ? VAULT_PART_SUFFIX : VAULT_BIN_SUFFIX;
    /* UINT32_MAX with the longer of the two on-disk suffixes. */
    char tail[sizeof("/4294967295" VAULT_PART_SUFFIX)];
    int n = snprintf(tail, sizeof(tail), "/%0*" PRIu32 "%s", VAULT_PAYLOAD_DIGITS, id, suffix);
    return n > 0 && (size_t)n < sizeof(tail) && vault_join_path(root, tail, out);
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
