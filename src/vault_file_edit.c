/** @file
 * @brief Edit, hide, restore and reclaim existing vault files.
 *
 * Check permissions against current state under the index lock. A hidden
 * entry is editable. A deleted entry remains indexed for cleanup retries.
 * None of these operations allocate an ID or publish a new payload.
 */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault.h"
#include "vault_destination.h"
#include "vault_live.h"
#include "vault_lookup.h"
#include "vault_files.h"
#include "vault_payload.h"
#include "vault_staging.h"
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#else
#include <unistd.h>
#define CLOSE storage_close
#endif

/* Select by index state only. Callers still check board or owner rights.
 * Hiding keeps an entry available for editing and restoration. Deletion
 * also hides it, but only the raw index lookup can find it for cleanup. */
static const VaultFileState *retained_file(Vault *v, uint32_t id) {
    const VaultFileState *file = vault_lookup_indexed(v, id);
    return file && !file->deleted ? file : NULL;
}

VaultResult vault_restore(Vault *v, const Principal *p, uint32_t id) {
    int fd;
    VaultResult r = vault_lookup_begin(v, id, vault_access_or_manager(p, CAP_VAULT_READ), &fd);
    if (r != VAULT_OK) {
        return r;
    }
    const VaultFileState *file = retained_file(v, id);
    if (!file) {
        r = VAULT_NOT_FOUND;
    } else if (!vault_access_category(&v->catalog, p, file->entry.category)) {
        r = VAULT_DENIED;
    } else if (file->hidden) {
        /* The payload guard can run between blocks. Do not borrow across it. */
        uint32_t size = file->entry.size;
        unsigned char expected[32];
        memcpy(expected, file->entry.sha256, sizeof(expected));
        int blob = vault_open_payload(v->root, id, &size);
        r = VAULT_STORAGE;
        if (blob >= 0) {
            r = vault_payload_restore(&v->guard, blob, size, expected);
            CLOSE(blob);
        }
        if (r == VAULT_OK) {
            r = vault_index_append_event(v, fd, 'S', id, vault_live_origin(p), "");
        }
    }
    CLOSE(fd);
    return r;
}

static VaultResult change(Vault *v, const Principal *p, uint32_t id, const char *category) {
    if (!vault_access_or_manager(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_file_id_valid(id) || (category && !vault_category_valid(category))) {
        return VAULT_INVALID;
    }
    VaultLockedDestination locked;
    VaultResult r = vault_lock_destination(v, p, category, VAULT_RESOLVE_TARGET, &locked);
    if (r != VAULT_OK) {
        return r;
    }
    const VaultFileState *file =
        category ? vault_lookup_published(v, id) : vault_lookup_indexed(v, id);
    if (!file) {
        r = VAULT_NOT_FOUND;
    } else if (!vault_access_pair(&v->catalog, p, file->entry.category, &locked.target)) {
        r = VAULT_DENIED;
    } else if (category ? strcmp(category, file->entry.category) != 0 : !file->hidden) {
        r = vault_index_append_event(v, locked.index_fd, category ? 'C' : 'H', id,
                                     vault_live_origin(p), category ? category : "");
    }
    CLOSE(locked.index_fd);
    return r;
}

VaultResult vault_category(Vault *v, const Principal *p, uint32_t id, const char *category) {
    return category ? change(v, p, id, category) : VAULT_INVALID;
}
VaultResult vault_hide(Vault *v, const Principal *p, uint32_t id) {
    return change(v, p, id, NULL);
}

/* Record deletion first. Recheck permissions even when retrying just the
 * cleanup. The borrowed file must not be used after writing the event. */
static VaultResult reclaim_locked(Vault *v, int fd, const Principal *p, uint32_t id) {
    const VaultFileState *file = vault_lookup_indexed(v, id);
    if (!file) {
        return VAULT_NOT_FOUND;
    }
    const VaultEntry *entry = &file->entry;
    if (!vault_access_reclaim(&v->catalog, p, entry)) {
        return VAULT_DENIED;
    }
    if (!file->deleted) {
        VaultResult result = vault_index_append_event(v, fd, 'F', id, vault_live_origin(p), "");
        if (result != VAULT_OK) {
            return result;
        }
    }
    return vault_discard_file(v->root, id);
}

VaultResult vault_reclaim(Vault *v, const Principal *p, uint32_t id) {
    int fd;
    VaultResult result =
        vault_lookup_begin(v, id, vault_access_or_manager(p, CAP_VAULT_UPLOAD), &fd);
    if (result == VAULT_OK) {
        result = reclaim_locked(v, fd, p, id);
        CLOSE(fd);
    }
    return result;
}

/* File ownership never authorizes a rename or ownership transfer. The
 * description checks both board permissions; the ASCII flag checks upload.
 */
static VaultResult file_property(Vault *v, const Principal *p, uint32_t id, VaultProperty kind,
                                 const char *value) {
    if (kind == VAULT_EDIT_DESCRIPTION) {
        if (!vault_access_or_manager(p, CAP_VAULT_UPLOAD | CAP_VAULT_READ)) {
            return VAULT_DENIED;
        }
    } else if (!vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_file_id_valid(id) || !vault_property_valid(kind, value)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = vault_index_begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    /* Hidden entries remain editable. Only an unchanged description skips
     * the event, and only after the caller has passed the same checks.
     */
    const VaultFileState *file = retained_file(v, id);
    if (!file) {
        result = VAULT_NOT_FOUND;
    } else if (!vault_access_property(&v->catalog, p, &file->entry, kind)) {
        result = VAULT_DENIED;
    } else if (kind != VAULT_EDIT_DESCRIPTION || strcmp(file->entry.description, value)) {
        result = vault_index_append_event(v, fd, (char)kind, id, vault_live_origin(p), value);
    }
    CLOSE(fd);
    return result;
}

VaultResult vault_description(Vault *v, const Principal *p, uint32_t id, const char *text) {
    return file_property(v, p, id, VAULT_EDIT_DESCRIPTION, text);
}

VaultResult vault_rename(Vault *v, const Principal *p, uint32_t id, const char *name) {
    return file_property(v, p, id, VAULT_EDIT_NAME, name);
}

VaultResult vault_owner(Vault *v, const Principal *p, uint32_t id, const char *subject) {
    return file_property(v, p, id, VAULT_EDIT_OWNER, subject);
}

VaultResult vault_ascii(Vault *v, const Principal *p, uint32_t id, int ascii) {
    if (ascii != 0 && ascii != 1) {
        return VAULT_INVALID;
    }
    return file_property(v, p, id, VAULT_EDIT_ASCII, ascii ? "1" : "0");
}
