/**
 * @file vault_board_path.h
 * @brief Component operations on virtual file board names.
 */
#ifndef LINER_VAULT_BOARD_PATH_H
#define LINER_VAULT_BOARD_PATH_H

#include <string.h>

/** Return the borrowed suffix below parent, or NULL for the parent itself
 * or an unrelated name. The root has no separator. Compare whole components
 * byte for byte without normalizing old categories. parent_bytes must equal
 * strlen(parent) and can be reused across a page of already visible names.
 */
static inline const char *vault_descendant_path(const char *name, const char *parent,
                                                size_t parent_bytes) {
    if (!parent_bytes) {
        return *name ? name : NULL;
    }
    if (strncmp(name, parent, parent_bytes) || name[parent_bytes] != '/') {
        return NULL;
    }
    return name + parent_bytes + 1;
}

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
