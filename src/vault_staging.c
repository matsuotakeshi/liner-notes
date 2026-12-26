#define _POSIX_C_SOURCE 200809L
#include "vault_staging.h"
#include "vault_files.h"
#include "storage_sqlite.h"
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define STAGE_CLOSE _close
#define STAGE_SYNC _commit
#else
#define STAGE_CLOSE storage_close
#define STAGE_SYNC storage_sync
#endif

static VaultResult remove_synced(const char *root, uint32_t id, VaultPayloadKind kind) {
    if (!vault_remove_payload(root, id, kind) || !vault_sync_root(root)) {
        return VAULT_STORAGE;
    }
    return VAULT_OK;
}

VaultResult vault_discard_file(const char *root, uint32_t id) {
    return remove_synced(root, id, VAULT_BIN);
}

VaultResult vault_discard_upload(const char *root, uint32_t id) {
    if (!vault_remove_payload(root, id, VAULT_PART)) {
        return VAULT_STORAGE;
    }
    return vault_discard_file(root, id);
}

VaultResult vault_stage_new(const char *root, const VaultPayloadGuard *guard,
                            VaultPayloadOperation operation, int source, VaultEntry *entry) {
    if (operation != PAYLOAD_IMPORT && operation != PAYLOAD_COPY) {
        return VAULT_INVALID;
    }
    int target = vault_create_payload(root, entry->id);
    if (target < 0) {
        return VAULT_STORAGE;
    }
    unsigned char sum[32];
    int ok;
    if (operation == PAYLOAD_COPY) {
        ok = vault_payload_copy(guard, source, target, entry);
    } else {
        ok = vault_payload_import(source, target, entry->size, sum);
    }
    if (ok) {
        ok = !STAGE_SYNC(target);
    }
    STAGE_CLOSE(target);
    if (!ok || !vault_sync_root(root)) {
        /* Both the original failure and a failed cleanup report storage failure. */
        (void)vault_discard_file(root, entry->id);
        return VAULT_STORAGE;
    }
    if (operation == PAYLOAD_IMPORT) {
        memcpy(entry->sha256, sum, sizeof(sum));
    }
    return VAULT_OK;
}

VaultResult vault_stage_block(const char *root, const VaultPayloadGuard *guard, uint32_t id,
                              uint32_t reserved, uint32_t offset, const unsigned char *bytes,
                              size_t count, uint32_t *received) {
    VaultUploadPart part;
    VaultResult result = vault_open_upload_part(root, id, reserved, &part);
    if (result != VAULT_OK) {
        return result;
    }
    result = vault_payload_resume(guard, part.fd, part.size, offset, bytes, count);
    if (result == VAULT_OK && (STAGE_SYNC(part.fd) || !vault_sync_root(root))) {
        result = VAULT_STORAGE;
    }
    if (result == VAULT_OK) {
        uint32_t end = offset + (uint32_t)count;
        *received = end > part.size ? end : part.size;
    }
    STAGE_CLOSE(part.fd);
    return result;
}

/** Verify an already open payload against the reservation. The descriptor
 * and metadata remain owned by the caller. A mismatch is distinct from I/O failure.
 */
static VaultResult verify_upload(int blob, const VaultEntry *upload) {
    VaultResult r = vault_check_payload_length(blob, upload->size);
    if (r != VAULT_OK) {
        return r;
    }
    r = vault_payload_upload(blob, upload);
    if (r != VAULT_OK) {
        return r;
    }
    return STAGE_SYNC(blob) ? VAULT_STORAGE : VAULT_OK;
}

/** Under the index lock, stage verified data without publishing it in the index.
 * A retry may find the numbered file already linked. Verify it again and never
 * replace it. Keep the two directory syncs on either side of part removal.
 */
VaultResult vault_stage_upload(const char *root, uint32_t id, const VaultEntry *upload) {
    VaultUploadSource source;
    VaultResult r = vault_open_upload_finish(root, id, upload->size, &source);
    if (r != VAULT_OK) {
        return r;
    }
    r = verify_upload(source.fd, upload);
    STAGE_CLOSE(source.fd);
    if (r != VAULT_OK) {
        return r;
    }
    if (!source.staged && !vault_link_upload(root, id)) {
        return VAULT_STORAGE;
    }
    if (!vault_sync_root(root)) {
        return VAULT_STORAGE;
    }
    return remove_synced(root, id, VAULT_PART);
}
