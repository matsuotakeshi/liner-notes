/**
 * @file vault_board_path.h
 * @brief Component operations on virtual file board names.
 */
#ifndef LINER_VAULT_BOARD_PATH_H
#define LINER_VAULT_BOARD_PATH_H

#include <string.h>

/** Remove one component from a writable copy. The root is an empty string.
 * The caller handles command sentinels, validation and access checks. */
static inline void vault_trim_board_path(char *name) {
    char *slash = strrchr(name, '/');
    if (slash) {
        *slash = 0;
    } else {
        *name = 0;
    }
}

#endif
