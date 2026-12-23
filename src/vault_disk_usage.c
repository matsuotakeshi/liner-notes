#define _POSIX_C_SOURCE 200809L
/** @file
 * @brief Read disk usage without consulting or modifying journal state.
 */
#include "vault_disk_usage.h"
#include "vault_files.h"
#include <dirent.h>

/* Include unindexed files and count both suffixes when they coexist.
 * Resolve the size exactly as for live reservations. Close the directory
 * before consulting the reservation list or returning an error. */
VaultResult vault_disk_usage(const char *root, uint32_t last, VaultUsage *out) {
    VaultUsage usage = {.highest = last};
    DIR *dir = opendir(root);
    if (!dir) {
        return VAULT_STORAGE;
    }
    struct dirent *de;
    VaultResult result = VAULT_OK;
    while ((de = readdir(dir)) != NULL) {
        uint32_t number;
        VaultPayloadKind kind;
        if (!vault_parse_payload(de->d_name, &number, &kind)) {
            continue;
        }
        uint64_t bytes = 0;
        char file[VAULT_PATH_CAPACITY];
        if (!vault_file_id_valid(number) ||
            vault_payload_size(root, number, kind, file, &bytes) != PAYLOAD_PRESENT ||
            !vault_usage_payload(&usage, number, bytes)) {
            result = VAULT_STORAGE;
            break;
        }
    }
    closedir(dir);
    if (result == VAULT_OK) {
        *out = usage;
    }
    return result;
}

/* Upload status prefers the staged name, but accounting needs both sizes.
 * A missing name contributes zero. Always probe in the same order. */
VaultResult vault_disk_reservation(const char *root, uint32_t id, uint32_t reserved,
                                   VaultUsage *usage) {
    char file[VAULT_PATH_CAPACITY];
    uint64_t bin = 0;
    uint64_t part = 0;
    VaultPayloadStatus stored = vault_payload_size(root, id, VAULT_BIN, file, &bin);
    VaultPayloadStatus partial = vault_payload_size(root, id, VAULT_PART, file, &part);
    if (stored == PAYLOAD_ERROR || partial == PAYLOAD_ERROR ||
        !vault_usage_reservation(usage, reserved, bin, part)) {
        return VAULT_STORAGE;
    }
    return VAULT_OK;
}
