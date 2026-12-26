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

enum { VAULT_ROOT_CAPACITY = 3500, VAULT_PATH_CAPACITY = 4096, VAULT_PAYLOAD_DIGITS = 8 };
#define VAULT_INDEX_NAME "index.dat"
#define VAULT_BIN_SUFFIX ".bin"
#define VAULT_PART_SUFFIX ".part"

typedef enum { VAULT_BIN, VAULT_PART } VaultPayloadKind;

/** Build the index name for a validated root. Reject truncated paths. */
static inline int vault_index_path(const char *root, char out[VAULT_PATH_CAPACITY]) {
    int n = snprintf(out, VAULT_PATH_CAPACITY, "%s/" VAULT_INDEX_NAME, root);
    return n > 0 && n < VAULT_PATH_CAPACITY;
}

/** Build a numbered file name. The padding is a minimum, not an ID limit.
 * The caller supplies a validated root and may use out only on success.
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

/** Identify canonical disk names, including zero and IDs outside the vault
 * policy. Allocation must reject these IDs rather than skip the files.
 * Write both outputs only on a complete match.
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
