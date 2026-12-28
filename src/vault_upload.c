/** @file
 * @brief Work on existing vault upload reservations.
 *
 * New IDs and quota checks belong to registration. For an existing ID,
 * recheck the caller against the locked index on each operation. Staging
 * owns the payload descriptors. This module owns the lock through the
 * final status copy or publication, cancellation or protocol record.
 */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault.h"
#include "vault_access.h"
#include "vault_live.h"
#include "vault_lookup.h"
#include "vault_files.h"
#include "vault_staging.h"
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#else
#include <unistd.h>
#define CLOSE storage_close
#endif

typedef enum { UPLOAD_OWNER, UPLOAD_OWNER_OR_MANAGER } UploadScope;

/* Called under the vault lock. Only success returns a borrowed cell. Consume it
 * before another file lookup, a guard callback or a journal write can evict it.
 * Management access applies to status and cancellation only. */
static VaultResult upload_access(Vault *v, const Principal *p, uint32_t id, UploadScope scope,
                                 const VaultFileState **out) {
    if (!vault_file_id_valid(id)) {
        return VAULT_INVALID;
    }
    const VaultFileState *file = vault_lookup_slot(v, id);
    if (!file || !file->state) {
        return VAULT_NOT_FOUND;
    }
    if (scope != UPLOAD_OWNER_OR_MANAGER || !vault_capable(p, CAP_VAULT_MANAGE)) {
        int committed = file->state == VAULT_UPLOAD_COMMITTED;
        if (committed && file->hidden) {
            return VAULT_NOT_FOUND;
        }
        const char *category = committed ? file->entry.category : file->upload.category;
        if (!vault_capable(p, CAP_VAULT_UPLOAD) || strcmp(file->upload.publisher, p->subject) ||
            !vault_access_existing(&v->catalog, p, category, VAULT_FILE_UPLOAD)) {
            return VAULT_DENIED;
        }
    }
    *out = file;
    return VAULT_OK;
}

typedef struct {
    int index_fd;
    const VaultFileState *reservation;
} LockedUpload;

/** Only success transfers the index lock to the caller. The reservation is
 * borrowed under the same cache restrictions as upload_access. */
static VaultResult lock_upload(Vault *v, const Principal *p, uint32_t id, UploadScope scope,
                               LockedUpload *locked) {
    int fd;
    VaultResult result = vault_index_begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    result = upload_access(v, p, id, scope, &locked->reservation);
    if (result != VAULT_OK) {
        CLOSE(fd);
        return result;
    }
    locked->index_fd = fd;
    return VAULT_OK;
}

/* Status and cancellation share the management exception. Reject a missing
 * grant before opening the index, then check the reservation under lock.
 * Writing and finishing remain owner-only, even for a manager. */
static VaultResult lock_reviewable_upload(Vault *v, const Principal *p, uint32_t id,
                                          LockedUpload *locked) {
    if (!vault_access_or_manager(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    return lock_upload(v, p, id, UPLOAD_OWNER_OR_MANAGER, locked);
}

VaultResult vault_upload_status(Vault *v, const Principal *p, uint32_t id, VaultUpload *out) {
    LockedUpload locked;
    VaultResult result = lock_reviewable_upload(v, p, id, &locked);
    if (result != VAULT_OK) {
        return result;
    }
    const VaultFileState *reservation = locked.reservation;
    memset(out, 0, sizeof(*out));
    out->id = id;
    out->size = reservation->upload.size;
    out->state = reservation->state;
    memcpy(out->sha256, reservation->upload.sha256, sizeof(out->sha256));
    if (out->state == VAULT_UPLOAD_ACTIVE) {
        result = vault_upload_received(v->root, id, out->size, &out->received);
    } else if (out->state == VAULT_UPLOAD_COMMITTED) {
        out->received = out->size;
    }
    CLOSE(locked.index_fd);
    return result;
}
VaultResult vault_upload_write(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                               const unsigned char *bytes, size_t count, uint32_t *out) {
    if (count > VAULT_CHUNK) {
        *out = 0;
        return VAULT_INVALID;
    }
    return vault_upload_write_block(v, p, id, offset, bytes, count, out);
}

VaultResult vault_upload_write_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                                     const unsigned char *bytes, size_t count, uint32_t *out) {
    *out = 0;
    if (!vault_capable(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    if (!bytes || !count || count > VAULT_BLOCK) {
        return VAULT_INVALID;
    }
    LockedUpload locked;
    VaultResult result = lock_upload(v, p, id, UPLOAD_OWNER, &locked);
    if (result != VAULT_OK) {
        return result;
    }
    uint32_t reserved = locked.reservation->upload.size;
    if (locked.reservation->state != VAULT_UPLOAD_ACTIVE || offset > reserved ||
        count > reserved - offset) {
        result = VAULT_INVALID;
    } else {
        result = vault_stage_block(v->root, &v->guard, id, reserved, offset, bytes, count, out);
    }
    CLOSE(locked.index_fd);
    return result;
}

/* Do not close the reservation until both names are gone. Unlike
 * reclaim, the cancellation record follows cleanup and directory sync. */
static VaultResult cancel_active_upload(Vault *v, int fd, const Principal *p, uint32_t id) {
    VaultResult result = vault_discard_upload(v->root, id);
    if (result != VAULT_OK) {
        return result;
    }
    return vault_index_append_event(v, fd, 'X', id, vault_live_origin(p), "");
}

VaultResult vault_upload_cancel(Vault *v, const Principal *p, uint32_t id) {
    LockedUpload locked;
    VaultResult result = lock_reviewable_upload(v, p, id, &locked);
    if (result != VAULT_OK) {
        return result;
    }
    if (locked.reservation->state == VAULT_UPLOAD_COMMITTED) {
        result = VAULT_INVALID;
    } else if (locked.reservation->state == VAULT_UPLOAD_ACTIVE) {
        result = cancel_active_upload(v, locked.index_fd, p, id);
    }
    CLOSE(locked.index_fd);
    return result;
}

VaultResult vault_upload_finish(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    if (!vault_capable(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    LockedUpload locked;
    VaultResult result = lock_upload(v, p, id, UPLOAD_OWNER, &locked);
    if (result != VAULT_OK) {
        return result;
    }
    if (locked.reservation->state == VAULT_UPLOAD_ACTIVE) {
        /* Verification can call the guard and evict the borrowed reservation. */
        VaultEntry upload = locked.reservation->upload;
        result = vault_stage_upload(v->root, id, &upload);
        if (result == VAULT_OK) {
            result =
                vault_index_append_event(v, locked.index_fd, 'P', id, vault_live_origin(p), "");
        }
    } else if (locked.reservation->state != VAULT_UPLOAD_COMMITTED) {
        result = VAULT_INVALID;
    }
    if (result == VAULT_OK) {
        *out = vault_index_file(v, id)->entry;
    }
    CLOSE(locked.index_fd);
    return result;
}

/* Under the index lock, check the original uploader before comparing labels.
 * A retry must succeed even when only the reserved outcome slot remains. */
static VaultResult log_upload_protocol(Vault *v, int fd, const Principal *p, uint32_t id,
                                       const char *protocol) {
    const VaultFileState *file = vault_lookup_slot(v, id);
    if (!file) {
        return VAULT_NOT_FOUND;
    }
    if (!file->upload.id || strcmp(file->upload.publisher, p->subject)) {
        return VAULT_DENIED;
    }
    if (!strcmp(file->protocol, protocol)) {
        return VAULT_OK;
    }
    if (!vault_index_has_room(v, 1)) {
        return VAULT_LIMIT;
    }
    return vault_index_append_event(v, fd, 'Q', id, vault_live_origin(p), protocol);
}

VaultResult vault_upload_protocol(Vault *v, const Principal *p, uint32_t id, const char *protocol) {
    if (!vault_protocol_fits(protocol) || !vault_category_valid(protocol)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = vault_index_begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    result = log_upload_protocol(v, fd, p, id, protocol);
    CLOSE(fd);
    return result;
}
