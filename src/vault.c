/** @file
 * @brief Register new vault IDs for imports, reservations and copies.
 *
 * Keep quota, ID allocation and initial publication under one index lock.
 * A successful reservation leaves the remaining work to vault_upload.c.
 */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault_index.h"
#include "hex_lower.h"
#include "vault_record.h"
#include "vault_catalog.h"
#include "vault_access.h"
#include "vault_lookup.h"
#include "vault_destination.h"
#include "vault_live.h"
#include "vault_files.h"
#include "vault_disk_usage.h"
#include "vault_file_state.h"
#include "runtime_limits.h"
#include "vault.h"
#include "vault_paths.h"
#include "store_limits.h"
#include <string.h>
#include <fcntl.h>
#include "vault_payload.h"
#include "vault_staging.h"
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#else
#include <unistd.h>
#define CLOSE storage_close
#endif

void vault_hex(const unsigned char hash[32], char text[65]) {
    hex_lower_encode(text, hash, 32);
}
const char *vault_result_name(VaultResult r) {
    static const char *names[] = {"OK",   "DENIED",  "NOT_FOUND", "INVALID",
                                  "BUSY", "STORAGE", "LIMIT"};
    return r <= VAULT_LIMIT ? names[r] : "STORAGE";
}

VaultResult vault_lock_destination(Vault *v, const Principal *p, const char *name,
                                   VaultDestinationRule rule, VaultLockedDestination *locked) {
    VaultResult result = vault_index_begin(v, &locked->index_fd);
    if (result != VAULT_OK) {
        return result;
    }
    if (!vault_resolve_destination(&v->catalog, name, &locked->target)) {
        result = rule == VAULT_REQUIRE_UPLOAD ? VAULT_DENIED : VAULT_INVALID;
    } else if (rule == VAULT_REQUIRE_UPLOAD &&
               !vault_access_destination(&v->catalog, p, &locked->target)) {
        result = VAULT_DENIED;
    }
    if (result != VAULT_OK) {
        CLOSE(locked->index_fd);
    }
    return result;
}

VaultResult vault_board_check(Vault *v, const Principal *p, const char *category) {
    if (!vault_capable(p, CAP_VAULT_UPLOAD) || !vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_board_path_valid(category)) {
        return VAULT_INVALID;
    }
    VaultLockedDestination locked;
    VaultResult result = vault_lock_destination(v, p, category, VAULT_REQUIRE_UPLOAD, &locked);
    if (result == VAULT_OK) {
        CLOSE(locked.index_fd);
    }
    return result;
}

/* Accessing a reservation can evict a cached entry. Pass the measurement
 * layer only the ID and the reserved length copied under the index lock. */
static VaultResult measure_usage(Vault *v, VaultUsage *usage) {
    VaultResult result = vault_disk_usage(v->root, v->last, usage);
    for (unsigned i = 0; result == VAULT_OK && i < v->active.count; i++) {
        uint32_t id = v->active.ids[i];
        uint32_t reserved = vault_index_file(v, id)->upload.size;
        result = vault_disk_reservation(v->root, id, reserved, usage);
    }
    return result;
}

/** Under the index lock, check journal space before examining payloads.
 * The caller has checked destination access and operation-specific limits.
 * The caller owns the candidate entry, not a borrowed index row. Quota
 * accounting may evict rows. Replace only the ID, and only on success.
 */
static VaultResult allocate_file_id(Vault *v, VaultEntry *entry, VaultEventBudget events) {
    if (!vault_index_has_room(v, events)) {
        return VAULT_LIMIT;
    }
    VaultUsage usage;
    VaultResult result = measure_usage(v, &usage);
    if (result != VAULT_OK) {
        return result;
    }
    if (!vault_quota_next(&v->quota, &usage, entry->size, &entry->id)) {
        return VAULT_LIMIT;
    }
    return VAULT_OK;
}

/* Under the index lock a fresh import needs one slot, a reservation also
 * needs its eventual outcome. Copies keep the original creation time. */
static VaultResult allocate_new_entry(Vault *v, VaultEntry *entry, VaultEntryKind kind) {
    if (kind == VAULT_RESERVATION && !vault_index_can_reserve(v, entry->publisher)) {
        return VAULT_LIMIT;
    }
    VaultEventBudget events = kind == VAULT_RESERVATION ? VAULT_UPLOAD_EVENTS : VAULT_SINGLE_EVENT;
    VaultResult result = allocate_file_id(v, entry, events);
    if (result == VAULT_OK) {
        entry->created = vault_live_time();
    }
    return result;
}

/* Tie the destination rule to the record kind before quota accounting.
 * Only success transfers the locked index to the publishing caller. */
static VaultResult lock_new_entry(Vault *v, const Principal *p, VaultEntry *entry,
                                  VaultEntryKind kind, int *index_fd) {
    VaultLockedDestination locked;
    VaultDestinationRule rule =
        kind == VAULT_RESERVATION ? VAULT_REQUIRE_UPLOAD : VAULT_RESOLVE_TARGET;
    VaultResult result = vault_lock_destination(v, p, entry->category, rule, &locked);
    if (result != VAULT_OK) {
        return result;
    }
    result = allocate_new_entry(v, entry, kind);
    if (result != VAULT_OK) {
        CLOSE(locked.index_fd);
        return result;
    }
    *index_fd = locked.index_fd;
    return VAULT_OK;
}

/* Both callers validate the category path before copying into a fresh entry.
 * Only allocate_file_id() assigns the ID, under the vault lock. */
static int prepare_entry(VaultEntry *entry, const Principal *p, const char *name,
                         const char *description, const char *category) {
    if (!vault_entry_text_valid(name, description, p->subject)) {
        return 0;
    }
    strcpy(entry->category, category);
    strcpy(entry->name, name);
    strcpy(entry->description, description);
    strcpy(entry->publisher, p->subject);
    return 1;
}

/** Under the index lock, borrow both source and index descriptors.
 * Once the file is staged, discard it only if the index cannot reference it.
 */
static VaultResult publish_payload(Vault *v, VaultPayloadOperation operation, int source,
                                   int index_fd, VaultEntry *entry) {
    VaultResult result = vault_stage_new(v->root, &v->guard, operation, source, entry);
    if (result != VAULT_OK) {
        return result;
    }
    result = vault_index_append_entry(v, index_fd, entry, VAULT_PUBLICATION);
    /* Denial and capacity errors precede the first write. A storage error
     * may mean the record was written but could not be synced. */
    if (result != VAULT_DENIED && result != VAULT_LIMIT) {
        return result;
    }
    VaultResult cleanup = vault_discard_file(v->root, entry->id);
    return cleanup == VAULT_OK ? result : cleanup;
}

/* Borrow the source. Check its size before locking the index and resolving
 * the destination. An unreadable size historically reports VAULT_LIMIT. */
static VaultResult import_open_file(Vault *v, const Principal *p, int source_fd, VaultEntry *entry,
                                    VaultEntry *out) {
    uint64_t size;
    if (vault_measure_payload(source_fd, &size) != VAULT_OK || size > ln_file_byte_limit()) {
        return VAULT_LIMIT;
    }
    entry->size = (uint32_t)size;
    int index_fd;
    VaultResult result = lock_new_entry(v, p, entry, VAULT_PUBLICATION, &index_fd);
    if (result != VAULT_OK) {
        return result;
    }
    result = publish_payload(v, PAYLOAD_IMPORT, source_fd, index_fd, entry);
    if (result == VAULT_OK) {
        *out = *entry;
    }
    CLOSE(index_fd);
    return result;
}

VaultResult vault_import(Vault *v, const Principal *p, const char *source, const char *name,
                         const char *description, VaultEntry *out) {
    return vault_import_in(v, p, source, name, description, "", out);
}

VaultResult vault_import_in(Vault *v, const Principal *p, const char *source, const char *name,
                            const char *description, const char *category, VaultEntry *out) {
    if (!vault_capable(p, CAP_VAULT_MANAGE)) {
        return VAULT_DENIED;
    }
    VaultEntry entry = {0};
    if (!vault_board_path_valid(category) ||
        !prepare_entry(&entry, p, name, description, category)) {
        return VAULT_INVALID;
    }
    int source_fd = vault_open_regular(source, O_RDONLY);
    if (source_fd < 0) {
        return VAULT_STORAGE;
    }
    VaultResult result = import_open_file(v, p, source_fd, &entry, out);
    CLOSE(source_fd);
    return result;
}

VaultResult vault_upload_start(Vault *v, const Principal *p, uint32_t size,
                               const unsigned char hash[32], const char *name,
                               const char *description, uint32_t *id) {
    return vault_upload_start_in(v, p, size, hash, name, description, "", id);
}
VaultResult vault_upload_start_in(Vault *v, const Principal *p, uint32_t size,
                                  const unsigned char hash[32], const char *name,
                                  const char *description, const char *category, uint32_t *id) {
    if (size > ln_file_byte_limit()) {
        return VAULT_LIMIT;
    }
    *id = 0;
    if (!vault_capable(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    if (size > VAULT_MAX_BYTES)
        return VAULT_LIMIT;
    VaultEntry entry = {0};
    if (!vault_board_path_valid(category) || !hash ||
        !prepare_entry(&entry, p, name, description, category)) {
        return VAULT_INVALID;
    }
    entry.size = size;
    memcpy(entry.sha256, hash, sizeof(entry.sha256));
    int index_fd;
    VaultResult result = lock_new_entry(v, p, &entry, VAULT_RESERVATION, &index_fd);
    if (result != VAULT_OK) {
        return result;
    }
    result = vault_index_append_entry(v, index_fd, &entry, VAULT_RESERVATION);
    if (result == VAULT_OK) {
        *id = entry.id;
    }
    CLOSE(index_fd);
    return result;
}

/* Under the index lock, copy the source metadata before quota accounting
 * can evict the borrowed file. Never use the new ID to open the source. */
static VaultResult prepare_copy(Vault *v, const Principal *p, uint32_t id, const char *category,
                                VaultEntry *copy) {
    const VaultFileState *file = vault_lookup_published(v, id);
    if (!file) {
        return VAULT_NOT_FOUND;
    }
    *copy = file->entry;
    if (!vault_access_copy(&v->catalog, p, copy->category, category)) {
        return VAULT_DENIED;
    }
    if (copy->size > ln_file_byte_limit()) {
        return VAULT_LIMIT;
    }
    return allocate_file_id(v, copy, VAULT_COPY_EVENTS);
}

/* The publication keeps the source publisher. Each subsequent event records
 * the copying operator at the time of that write and has its own guard. */
static VaultResult record_copy_metadata(Vault *v, int fd, const Principal *p,
                                        const VaultEntry *copy) {
    VaultResult result =
        vault_index_append_event(v, fd, 'Q', copy->id, vault_live_origin(p), "COPY");
    if (result != VAULT_OK || !copy->ascii) {
        return result;
    }
    return vault_index_append_event(v, fd, 'T', copy->id, vault_live_origin(p), "1");
}

/* The caller holds the index lock. Open the original number, not the newly
 * allocated copy ID. Only publish_payload may discard an unpublished target.
 * A later failure leaves the publication and any earlier metadata intact. */
static VaultResult copy_locked(Vault *v, int index_fd, const Principal *p, uint32_t original,
                               const char *category, VaultEntry *out) {
    VaultEntry copy;
    VaultResult result = prepare_copy(v, p, original, category, &copy);
    if (result != VAULT_OK) {
        return result;
    }
    int source = vault_open_payload(v->root, original, NULL);
    if (source < 0) {
        return VAULT_STORAGE;
    }
    strcpy(copy.category, category);
    result = publish_payload(v, PAYLOAD_COPY, source, index_fd, &copy);
    if (result == VAULT_OK) {
        result = record_copy_metadata(v, index_fd, p, &copy);
    }
    if (result == VAULT_OK) {
        *out = copy;
    }
    CLOSE(source);
    return result;
}

VaultResult vault_copy(Vault *v, const Principal *p, uint32_t id, const char *category,
                       VaultEntry *out) {
    if (!vault_board_path_valid(category)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = vault_index_begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    result = copy_locked(v, fd, p, id, category, out);
    CLOSE(fd);
    return result;
}
