#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault_index.h"
#include "hex_lower.h"
#include "vault_record.h"
#include "vault_catalog.h"
#include "vault_access.h"
#include "vault_lookup.h"
#include "vault_live.h"
#include "vault_files.h"
#include "vault_disk_usage.h"
#include "vault_file_state.h"
#include "runtime_limits.h"
#include "vault.h"
#include "vault_paths.h"
#include "store_limits.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include "board_password.h"
#include "vault_payload.h"
#include "vault_staging.h"
#include <openssl/crypto.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#else
#include <unistd.h>
#define CLOSE storage_close
#endif
_Static_assert(sizeof(((VaultBoard *)0)->display) == VAULT_BOARD_DISPLAY_BYTES + 1,
               "board display size");
_Static_assert(sizeof(((VaultBoard *)0)->sigop) == VAULT_BOARD_SIGOP_BYTES + 1, "board SIGOP size");
_Static_assert(sizeof(((VaultBoard *)0)->info) == VAULT_GUIDE_BYTES + 1, "board guide size");
void vault_hex(const unsigned char hash[32], char text[65]) {
    hex_lower_encode(text, hash, 32);
}
const char *vault_result_name(VaultResult r) {
    static const char *names[] = {"OK",   "DENIED",  "NOT_FOUND", "INVALID",
                                  "BUSY", "STORAGE", "LIMIT"};
    return r <= VAULT_LIMIT ? names[r] : "STORAGE";
}

typedef enum { RESOLVE_TARGET, REQUIRE_UPLOAD } DestinationRule;

typedef struct {
    int index_fd;
    VaultDestination target;
} LockedDestination;

/** Refresh and resolve the target under one index lock. Only a successful
 * caller owns index_fd and must close it after using the target. Import and
 * category changes check management separately. Copy checks its source first.
 */
static VaultResult lock_destination(Vault *v, const Principal *p, const char *name,
                                    DestinationRule rule, LockedDestination *locked) {
    VaultResult result = vault_index_begin(v, &locked->index_fd);
    if (result != VAULT_OK) {
        return result;
    }
    if (!vault_resolve_destination(&v->catalog, name, &locked->target)) {
        result = rule == REQUIRE_UPLOAD ? VAULT_DENIED : VAULT_INVALID;
    } else if (rule == REQUIRE_UPLOAD &&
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
    LockedDestination locked;
    VaultResult result = lock_destination(v, p, category, REQUIRE_UPLOAD, &locked);
    if (result == VAULT_OK) {
        CLOSE(locked.index_fd);
    }
    return result;
}

VaultResult vault_board_set(Vault *v, const Principal *p, const char *name, const char *read,
                            const char *upload) {
    if (!vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_board_path_valid(name) || strlen(read) > 64 || strlen(upload) > 64) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    /* Check the same serialized policy that replay will consume. An unchanged
     * policy still requires management rights but no write authorization. */
    VaultEventOrigin origin = vault_live_origin(p);
    char text[VAULT_EVENT_TEXT_BYTES + 1];
    vault_policy_format(text, name, read, upload);
    VaultPolicyTarget target;
    if (!vault_access_category(&v->catalog, p, name)) {
        r = VAULT_DENIED;
    } else if (!vault_catalog_target(&v->catalog, text, &target)) {
        r = VAULT_INVALID;
    } else if (target.index < 0 || strcmp(v->catalog.boards[target.index].policy.read, read) ||
               strcmp(v->catalog.boards[target.index].policy.upload, upload)) {
        r = vault_index_append_event(v, fd, 'B', 0, origin, text);
    }
    CLOSE(fd);
    return r;
}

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
    LockedDestination locked;
    VaultResult r = lock_destination(v, p, category, RESOLVE_TARGET, &locked);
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
    LockedDestination locked;
    DestinationRule rule = kind == VAULT_RESERVATION ? REQUIRE_UPLOAD : RESOLVE_TARGET;
    VaultResult result = lock_destination(v, p, entry->category, rule, &locked);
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

static int vault_board_has_files(Vault *v, const char *name) {
    VaultFileRange files = vault_index_range(v, 1, v->last + 1);
    uint32_t id;
    while (vault_index_next_id(v, &files, &id)) {
        const VaultFileState *file = vault_index_file(v, id);
        if (!file->deleted &&
            ((file->entry.id && !strcmp(file->entry.category, name)) ||
             (file->state == VAULT_UPLOAD_ACTIVE && !strcmp(file->upload.category, name)))) {
            return 1;
        }
    }
    return 0;
}

/** Recheck delegation against the loaded index. A delegated SIGOP change
 * goes through the per-record quota and authorization checks directly.
 */
static VaultResult set_metadata_locked(Vault *v, int fd, const Principal *p, const char *name,
                                       char kind, const char *value, int menu) {
    int index = vault_catalog_index(&v->catalog, name);
    if (index < 0) {
        return VAULT_NOT_FOUND;
    }
    int scope = kind == 'o' ? vault_catalog_parent(&v->catalog, (unsigned)index) : index;
    if (!vault_access_manage(&v->catalog, p, scope)) {
        return VAULT_DENIED;
    }
    uint32_t id = (uint32_t)index + 1;
    if (kind == 'o' && !vault_capable(p, CAP_VAULT_MANAGE)) {
        return vault_index_append_event(v, fd, kind, id, vault_live_origin(p), value);
    }
    if (menu && vault_board_has_files(v, name)) {
        return VAULT_INVALID;
    }
    if (!vault_index_has_room(v, vault_metadata_slots(kind, value))) {
        return VAULT_LIMIT;
    }
    if (kind != 'i') {
        return vault_index_append_event(v, fd, kind, id, vault_live_origin(p), value);
    }
    return vault_index_append_guide(v, fd, id, vault_live_origin(p), value, VAULT_GUIDE_LIVE);
}

VaultResult vault_board_metadata(Vault *v, const Principal *p, const char *name, char kind,
                                 const char *value) {
    if (!vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    /* Other metadata events leave the layout untouched and never request MENU. */
    VaultBoardLayout layout = {0};
    if (!vault_board_path_valid(name) || !vault_board_metadata_valid(kind, value, &layout)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r == VAULT_OK) {
        r = set_metadata_locked(v, fd, p, name, kind, value, layout.menu);
        CLOSE(fd);
    }
    return r;
}

_Static_assert((int)BOARD_PASSWORD_TEXT == (int)VAULT_BOARD_PASSWORD_BYTES,
               "vault board password record size");

VaultResult vault_password(Vault *v, const Principal *p, const char *name, const char *password) {
    if (!*password) {
        return vault_board_metadata(v, p, name, 'p', "");
    }
    char encoded[BOARD_PASSWORD_TEXT + 1];
    BoardPasswordResult status = board_password_create(password, encoded);
    if (status != BOARD_PASSWORD_OK) {
        return status == BOARD_PASSWORD_INVALID ? VAULT_INVALID : VAULT_STORAGE;
    }
    VaultResult result = vault_board_metadata(v, p, name, 'p', encoded);
    OPENSSL_cleanse(encoded, sizeof(encoded));
    return result;
}

/* Keep the historical vault scanner, including its handling of uppercase hex.
 * The catalog has already checked the record length and separator. */
static int read_password_field(const char *text, unsigned char *out, size_t count) {
    for (size_t i = 0; i < count; i++) {
        unsigned value;
        if (sscanf(text + 2 * i, "%2x", &value) != 1) {
            return 0;
        }
        out[i] = (unsigned char)value;
    }
    return 1;
}

/* The caller holds the index lock until it has copied the matching revision. */
static VaultResult check_board_password(const VaultCatalogBoard *board, const char *password) {
    unsigned char salt[BOARD_PASSWORD_SALT], expected[BOARD_PASSWORD_HASH];
    const char *hash = board->password + 2 * sizeof(salt) + 1;
    if (!read_password_field(board->password, salt, sizeof(salt)) ||
        !read_password_field(hash, expected, sizeof(expected))) {
        return VAULT_STORAGE;
    }
    BoardPasswordResult status = board_password_check(password, salt, expected);
    if (status == BOARD_PASSWORD_OK) {
        return VAULT_OK;
    }
    return status == BOARD_PASSWORD_INVALID ? VAULT_DENIED : VAULT_STORAGE;
}

VaultResult vault_unlock(Vault *v, const Principal *p, const char *name, const char *password,
                         uint32_t *id, uint32_t *revision) {
    if (!vault_capable(p, CAP_VAULT_READ) || strlen(password) > BOARD_PASSWORD_MAX_BYTES) {
        return VAULT_DENIED;
    }
    int fd;
    VaultResult result = vault_index_begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    int index = vault_catalog_index(&v->catalog, name);
    if (index < 0 || !v->catalog.boards[index].revision) {
        result = VAULT_NOT_FOUND;
    } else {
        const VaultCatalogBoard *board = &v->catalog.boards[index];
        result = check_board_password(board, password);
        if (result == VAULT_OK) {
            *id = (uint32_t)index + 1;
            *revision = board->revision;
        }
    }
    CLOSE(fd);
    return result;
}

int vault_log_policy(Vault *v, uint32_t file, unsigned *board, unsigned *keep) {
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r != VAULT_OK)
        return 0;
    const VaultFileState *state = vault_lookup_indexed(v, file);
    int i = state ? vault_catalog_index(&v->catalog, state->entry.category) : -1;
    *board = i >= 0 ? (unsigned)i + 1 : 0;
    *keep = i >= 0 ? v->catalog.boards[i].layout.keep : 0;
    CLOSE(fd);
    return 1;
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
