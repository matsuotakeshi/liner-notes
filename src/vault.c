#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault_index.h"
#include "hex_lower.h"
#include "vault_record.h"
#include "vault_catalog.h"
#include "vault_access.h"
#include "vault_board_view.h"
#include "vault_files.h"
#include "vault_disk_usage.h"
#include "vault_file_state.h"
#include "runtime_limits.h"
#include "vault.h"
#include "vault_filter.h"
#include "vault_paths.h"
#include "store_limits.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include "board_password.h"
#include "vault_payload.h"
#include "vault_staging.h"
#include <openssl/crypto.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#define SYNC _commit
#else
#include <unistd.h>
#define CLOSE storage_close
#define SYNC storage_sync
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
/* Only operations with an explicit management alternative use this gate.
 * Members need every requested bit. Board and publisher checks follow under lock. */
static int allowed_or_manager(const Principal *p, unsigned required) {
    return vault_capable(p, required) || vault_capable(p, CAP_VAULT_MANAGE);
}

static uint64_t timestamp(void) {
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now : 0;
}

static VaultEventOrigin live_origin(const Principal *p) {
    return (VaultEventOrigin){.actor = p->subject, .at = timestamp()};
}

/* Synthetic metadata in a compact index. Upload outcomes keep their uploader. */
static const VaultEventOrigin snapshot_origin = {.actor = "snapshot", .at = 0};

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

VaultResult vault_board_get(Vault *v, const Principal *p, const char *name, VaultBoard *out) {
    if (!vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_board_path_valid(name)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r == VAULT_OK) {
        r = vault_board_detail(&v->catalog, p, name, out);
        CLOSE(fd);
    }
    return r;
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
    VaultEventOrigin origin = live_origin(p);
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

typedef enum { PAGE_BOARDS, PAGE_FILES, PAGE_AUDIT } PageScope;

/** Clear old navigation first. Check capability before cursor and search terms
 * before touching the index. Only VAULT_OK hands a locked fd to the caller.
 * Categories use file IDs. News accepts a category without search validation. */
static VaultResult begin_page(Vault *v, const Principal *p, PageScope scope, uint32_t cursor,
                              const VaultFilter *filter, size_t *count, uint32_t *next, int *fd) {
    *count = 0;
    *next = 0;
    unsigned capability = scope == PAGE_AUDIT ? CAP_VAULT_MANAGE : CAP_VAULT_READ;
    if (!vault_capable(p, capability)) {
        return VAULT_DENIED;
    }
    uint32_t limit = scope == PAGE_BOARDS ? VAULT_CATALOG_CAPACITY : VAULT_ID_MAX;
    if (cursor > limit) {
        return VAULT_INVALID;
    }
    if (filter && filter->kind == VAULT_FILTER_SEARCH &&
        (!filter->query || !vault_text_valid(filter->query, 80, 1) ||
         (filter->category && !vault_category_valid(filter->category)))) {
        return VAULT_INVALID;
    }
    return vault_index_begin(v, fd);
}

VaultResult vault_boards(Vault *v, const Principal *p, uint32_t cursor,
                         VaultBoard out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    int fd;
    VaultResult r = begin_page(v, p, PAGE_BOARDS, cursor, NULL, count, next, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    *count = vault_board_page(&v->catalog, p, cursor, out, next);
    CLOSE(fd);
    return VAULT_OK;
}
/* Iterate [first, end) under the index lock. For sparse ranges the A and R
 * audit records are a sorted index of every assigned ID. Replay normalizes
 * entry tags and accepts each new ID only once, in increasing order.
 * Read current state and permissions separately. Never retain a borrowed cell.
 */
typedef struct {
    uint32_t first;
    uint32_t end;
    uint32_t event;
    int sparse;
} VaultFileRange;

static VaultFileRange file_range(const Vault *v, uint32_t first, uint32_t end) {
    /* A sparse pass needs at most one event and one file lookup per record.
     * Dense ranges can read the files directly, without touching the audit. */
    int sparse = first < end && v->event_count < (end - first) / 2;
    return (VaultFileRange){.first = first, .end = end, .sparse = sparse};
}

/* Page boundaries are numeric even when the iterator skips unassigned IDs.
 * The endpoint never exceeds last + 1 unless the range is already empty. */
static VaultFileRange page_file_range(const Vault *v, uint32_t start) {
    uint32_t available = start <= v->last ? v->last - start + 1 : 0;
    uint32_t span = available < VAULT_SCAN_IDS ? available : VAULT_SCAN_IDS;
    return file_range(v, start, start + span);
}

static int next_file_id(Vault *v, VaultFileRange *range, uint32_t *id) {
    if (!range->sparse) {
        if (range->first >= range->end) {
            return 0;
        }
        *id = range->first;
        range->first++;
        return 1;
    }
    while (range->event < v->event_count) {
        const VaultEvent *event = vault_index_event(v, range->event);
        range->event++;
        if (event->action != 'A' && event->action != 'R') {
            continue;
        }
        if (event->file >= range->end) {
            break;
        }
        if (event->file >= range->first) {
            *id = event->file;
            return 1;
        }
    }
    return 0;
}

/* Only for lookups under the index lock. A slot can represent a gap, an
 * upload or a published entry. Check the required state before using it.
 * The borrow expires on another file lookup, guard callback, write or unlock. */
static const VaultFileState *file_slot(Vault *v, uint32_t id) {
    return id && id <= v->last ? vault_index_file(v, id) : NULL;
}

/* Keep hidden and reclaimed entries for callers that need them. */
static const VaultFileState *indexed_file(Vault *v, uint32_t id) {
    const VaultFileState *file = file_slot(v, id);
    return file && file->entry.id ? file : NULL;
}

/* Select by index state only. Callers still check board or owner rights.
 * Hiding keeps an entry available for editing and restoration. Deletion
 * also hides it, but only the raw index lookup can find it for cleanup. */
static const VaultFileState *retained_file(Vault *v, uint32_t id) {
    const VaultFileState *file = indexed_file(v, id);
    return file && !file->deleted ? file : NULL;
}

static const VaultFileState *published_file(Vault *v, uint32_t id) {
    const VaultFileState *file = indexed_file(v, id);
    return file && !file->hidden ? file : NULL;
}

/* For a reader with CAP_VAULT_READ, missing and inaccessible files look alike. */
static const VaultFileState *visible_file(Vault *v, const Principal *p, uint32_t id) {
    const VaultFileState *file = published_file(v, id);
    if (!file || !vault_access_existing(&v->catalog, p, file->entry.category, VAULT_FILE_READ)) {
        return NULL;
    }
    return file;
}

/* Lists, searches and category totals must skip exactly the same files.
 * The range advances over gaps and inaccessible IDs. Consume the borrowed
 * entry before advancing again. Maintenance walks still need hidden slots. */
static const VaultEntry *next_visible_entry(Vault *v, const Principal *p, VaultFileRange *range) {
    uint32_t id;
    while (next_file_id(v, range, &id)) {
        const VaultFileState *file = visible_file(v, p, id);
        if (file) {
            return &file->entry;
        }
    }
    return NULL;
}

static uint32_t page_continuation(const Vault *v, uint32_t resume) {
    return resume <= v->last ? resume : 0;
}

/* A page can be empty and still have a continuation. Count every ID
 * against the scan budget, but only copy visible matches under the lock.
 */
static VaultResult file_page(Vault *v, const Principal *p, uint32_t cursor,
                             const VaultFilter *filter, VaultEntry out[VAULT_PAGE_ENTRIES],
                             size_t *count, uint32_t *next) {
    int fd;
    VaultResult result = begin_page(v, p, PAGE_FILES, cursor, filter, count, next, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    VaultFileRange page = page_file_range(v, cursor ? cursor : 1);
    uint32_t resume = page.end;
    const VaultEntry *entry;
    while ((entry = next_visible_entry(v, p, &page)) != NULL) {
        if (!vault_filter_matches(filter, entry, v->catalog.board_count != 0)) {
            continue;
        }
        out[(*count)++] = *entry;
        if (*count == VAULT_PAGE_ENTRIES) {
            resume = entry->id + 1;
            break;
        }
    }
    *next = page_continuation(v, resume);
    CLOSE(fd);
    return VAULT_OK;
}

VaultResult vault_search_field(Vault *v, const Principal *p, uint32_t cursor, const char *query,
                               const char *category, VaultSearchField field,
                               VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    const VaultFilter filter = {
        .kind = VAULT_FILTER_SEARCH, .category = category, .query = query, .field = field};
    return file_page(v, p, cursor, &filter, out, count, next);
}

VaultResult vault_search(Vault *v, const Principal *p, uint32_t cursor, const char *query,
                         const char *category, VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count,
                         uint32_t *next) {
    return vault_search_field(v, p, cursor, query, category, VAULT_SEARCH_ALL, out, count, next);
}
VaultResult vault_news(Vault *v, const Principal *p, uint32_t cursor, uint64_t since,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    return vault_news_in(v, p, cursor, since, NULL, out, count, next);
}
VaultResult vault_news_in(Vault *v, const Principal *p, uint32_t cursor, uint64_t since,
                          const char *category, VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count,
                          uint32_t *next) {
    const VaultFilter filter = {.kind = VAULT_FILTER_NEWS, .category = category, .since = since};
    return file_page(v, p, cursor, &filter, out, count, next);
}

/* Apply the operation's capability check before reporting an invalid ID.
 * Only success hands the caller a locked index for board and owner checks. */
static VaultResult begin_file(Vault *v, uint32_t id, int permitted, int *fd) {
    if (!permitted) {
        return VAULT_DENIED;
    }
    if (!vault_file_id_valid(id)) {
        return VAULT_INVALID;
    }
    return vault_index_begin(v, fd);
}

VaultResult vault_restore(Vault *v, const Principal *p, uint32_t id) {
    int fd;
    VaultResult r = begin_file(v, id, allowed_or_manager(p, CAP_VAULT_READ), &fd);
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
            r = vault_index_append_event(v, fd, 'S', id, live_origin(p), "");
        }
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_list(Vault *v, const Principal *p, uint32_t cursor,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    return vault_search(v, p, cursor, "", NULL, out, count, next);
}

/* Outside the page, only previously collected names can affect its rows.
 * Return a match in caller-owned memory, never a borrowed index entry. */
static VaultCategory *next_category_match(Vault *v, const Principal *p, VaultFileRange *range,
                                          VaultCategory *rows, size_t count) {
    const VaultEntry *entry;
    while ((entry = next_visible_entry(v, p, range)) != NULL) {
        VaultCategory *row = vault_category_match(rows, count, entry->category);
        if (row) {
            return row;
        }
    }
    return NULL;
}

/** Count each visible file at most once under the index lock. Only the window
 * supplies new names. Earlier files suppress duplicates, later ones affect
 * totals but never the continuation ID.
 */
static size_t category_page(Vault *v, const Principal *p, uint32_t start,
                            VaultCategory out[VAULT_PAGE_ENTRIES], uint32_t *next) {
    VaultCategoryWindow window = {0};
    VaultFileRange page = page_file_range(v, start);
    const VaultEntry *entry;
    while ((entry = next_visible_entry(v, p, &page)) != NULL) {
        vault_category_collect(&window, entry);
    }

    size_t remaining = window.used;
    VaultFileRange earlier = file_range(v, 1, start);
    VaultCategory *row;
    while (remaining && (row = next_category_match(v, p, &earlier, window.rows, window.used))) {
        if (row->count) {
            row->count = 0;
            remaining--;
        }
    }

    uint32_t resume = page.end;
    size_t count = vault_category_select(&window, out, &resume);
    *next = page_continuation(v, resume);
    VaultFileRange later = file_range(v, page.end, v->last + 1);
    while (count && (row = next_category_match(v, p, &later, out, count))) {
        row->count++;
    }
    return count;
}

VaultResult vault_categories(Vault *v, const Principal *p, uint32_t cursor,
                             VaultCategory out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    int fd;
    VaultResult r = begin_page(v, p, PAGE_FILES, cursor, NULL, count, next, &fd);
    if (r == VAULT_OK) {
        *count = category_page(v, p, cursor ? cursor : 1, out, next);
        CLOSE(fd);
    }
    return r;
}

VaultResult vault_audit(Vault *v, const Principal *p, uint32_t cursor, VaultEvent out[4],
                        size_t *count, uint32_t *next) {
    int fd;
    VaultResult r = begin_page(v, p, PAGE_AUDIT, cursor, NULL, count, next, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    uint32_t index = cursor ? cursor - 1 : 0;
    for (; index < v->event_count && *count < 4; index++) {
        out[(*count)++] = (*vault_index_event(v, index));
    }
    *next = index < v->event_count ? index + 1 : 0;
    CLOSE(fd);
    return VAULT_OK;
}

static VaultResult change(Vault *v, const Principal *p, uint32_t id, const char *category) {
    if (!allowed_or_manager(p, CAP_VAULT_READ)) {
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
    const VaultFileState *file = category ? published_file(v, id) : indexed_file(v, id);
    if (!file) {
        r = VAULT_NOT_FOUND;
    } else if (!vault_access_pair(&v->catalog, p, file->entry.category, &locked.target)) {
        r = VAULT_DENIED;
    } else if (category ? strcmp(category, file->entry.category) != 0 : !file->hidden) {
        r = vault_index_append_event(v, locked.index_fd, category ? 'C' : 'H', id, live_origin(p),
                                     category ? category : "");
    }
    CLOSE(locked.index_fd);
    return r;
}
VaultResult vault_category(Vault *v, const Principal *p, uint32_t id, const char *category) {
    return category ? change(v, p, id, category) : VAULT_INVALID;
}
typedef struct {
    int index_fd;
    int blob_fd;
    const VaultFileState *file;
} VaultReader;

static void close_reader(VaultReader *reader) {
    if (reader->blob_fd >= 0) {
        CLOSE(reader->blob_fd);
    }
    CLOSE(reader->index_fd);
}

/* On success the caller owns both descriptors. The file is borrowed under
 * the index lock until close_reader; do not look up another file in between. */
static VaultResult open_reader(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                               VaultReader *reader) {
    VaultResult r = begin_file(v, id, vault_capable(p, CAP_VAULT_READ), &reader->index_fd);
    if (r != VAULT_OK) {
        return r;
    }
    reader->blob_fd = -1;
    reader->file = visible_file(v, p, id);
    if (!reader->file) {
        r = VAULT_NOT_FOUND;
    } else if (offset > reader->file->entry.size) {
        r = VAULT_INVALID;
    } else {
        reader->blob_fd = vault_open_payload(v->root, id, &reader->file->entry.size);
        if (reader->blob_fd < 0) {
            r = VAULT_STORAGE;
        }
    }
    if (r != VAULT_OK) {
        close_reader(reader);
    }
    return r;
}

VaultResult vault_info(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    VaultReader reader;
    VaultResult r = open_reader(v, p, id, 0, &reader);
    if (r == VAULT_OK) {
        *out = reader.file->entry;
        close_reader(&reader);
    }
    return r;
}

VaultResult vault_read(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                       unsigned char out[VAULT_CHUNK], size_t *count) {
    return vault_read_block(v, p, id, offset, out, VAULT_CHUNK, count);
}
VaultResult vault_read_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                             unsigned char *out, size_t limit, size_t *count) {
    *count = 0;
    if (!out || !limit || limit > VAULT_BLOCK) {
        return VAULT_INVALID;
    }
    VaultReader reader;
    VaultResult r = open_reader(v, p, id, offset, &reader);
    if (r != VAULT_OK) {
        return r;
    }
    r = vault_payload_read(reader.blob_fd, reader.file->entry.size, offset, out, limit, count);
    close_reader(&reader);
    return r;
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
        entry->created = timestamp();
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

typedef enum { UPLOAD_OWNER, UPLOAD_OWNER_OR_MANAGER } UploadScope;

/* Called under the vault lock. Only success returns a borrowed cell. Consume it
 * before another file lookup, a guard callback or a journal write can evict it.
 * Management access applies to status and cancellation only. */
static VaultResult upload_access(Vault *v, const Principal *p, uint32_t id, UploadScope scope,
                                 const VaultFileState **out) {
    if (!vault_file_id_valid(id)) {
        return VAULT_INVALID;
    }
    const VaultFileState *file = file_slot(v, id);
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
    if (!allowed_or_manager(p, CAP_VAULT_UPLOAD)) {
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

/* Record deletion first. Recheck permissions even when retrying just the
 * cleanup. The borrowed file must not be used after writing the event. */
static VaultResult reclaim_locked(Vault *v, int fd, const Principal *p, uint32_t id) {
    const VaultFileState *file = indexed_file(v, id);
    if (!file) {
        return VAULT_NOT_FOUND;
    }
    const VaultEntry *entry = &file->entry;
    if (!vault_access_reclaim(&v->catalog, p, entry)) {
        return VAULT_DENIED;
    }
    if (!file->deleted) {
        VaultResult result = vault_index_append_event(v, fd, 'F', id, live_origin(p), "");
        if (result != VAULT_OK) {
            return result;
        }
    }
    return vault_discard_file(v->root, id);
}

VaultResult vault_reclaim(Vault *v, const Principal *p, uint32_t id) {
    int fd;
    VaultResult result = begin_file(v, id, allowed_or_manager(p, CAP_VAULT_UPLOAD), &fd);
    if (result == VAULT_OK) {
        result = reclaim_locked(v, fd, p, id);
        CLOSE(fd);
    }
    return result;
}

/* Do not close the reservation until both names are gone. Unlike
 * reclaim, the cancellation record follows cleanup and directory sync. */
static VaultResult cancel_active_upload(Vault *v, int fd, const Principal *p, uint32_t id) {
    VaultResult result = vault_discard_upload(v->root, id);
    if (result != VAULT_OK) {
        return result;
    }
    return vault_index_append_event(v, fd, 'X', id, live_origin(p), "");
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
            result = vault_index_append_event(v, locked.index_fd, 'P', id, live_origin(p), "");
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

/* File ownership never authorizes a rename or ownership transfer. The
 * description checks both board permissions; the ASCII flag checks upload.
 */
static VaultResult file_property(Vault *v, const Principal *p, uint32_t id, VaultProperty kind,
                                 const char *value) {
    if (kind == VAULT_EDIT_DESCRIPTION) {
        if (!allowed_or_manager(p, CAP_VAULT_UPLOAD | CAP_VAULT_READ)) {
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
        result = vault_index_append_event(v, fd, (char)kind, id, live_origin(p), value);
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
    VaultFileRange files = file_range(v, 1, v->last + 1);
    uint32_t id;
    while (next_file_id(v, &files, &id)) {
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
        return vault_index_append_event(v, fd, kind, id, live_origin(p), value);
    }
    if (menu && vault_board_has_files(v, name)) {
        return VAULT_INVALID;
    }
    if (!vault_index_has_room(v, vault_metadata_slots(kind, value))) {
        return VAULT_LIMIT;
    }
    if (kind != 'i') {
        return vault_index_append_event(v, fd, kind, id, live_origin(p), value);
    }
    return vault_index_append_guide(v, fd, id, live_origin(p), value, VAULT_GUIDE_LIVE);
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

typedef struct {
    char action;
    const char *value;
    int present;
} SnapshotField;

/* Only synthetic attributes use the snapshot origin. Visibility events have
 * an empty payload, so presence is independent of the value. Stop on the
 * first error, leaving the written prefix for the caller to discard. */
static VaultResult snapshot_fields(Vault *copy, int out, uint32_t id, const SnapshotField *fields,
                                   size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (!fields[i].present) {
            continue;
        }
        VaultResult r = vault_index_append_event(copy, out, fields[i].action, id, snapshot_origin,
                                                 fields[i].value);
        if (r != VAULT_OK) {
            return r;
        }
    }
    return VAULT_OK;
}

/** Emit a board before any child so replay can resolve its parent. */
static VaultResult snapshot_board(Vault *copy, int out, uint32_t id,
                                  const VaultCatalogBoard *board) {
    char text[VAULT_EVENT_TEXT_BYTES + 1];
    const VaultPolicy *policy = &board->policy;
    vault_policy_format(text, policy->name, policy->read, policy->upload);
    VaultResult r = vault_index_append_event(copy, out, 'B', 0, snapshot_origin, text);
    if (r != VAULT_OK) {
        return r;
    }
    const SnapshotField fields[] = {
        {'n', board->display, *board->display},
        {'o', board->sigop, *board->sigop},
        {'p', board->password, *board->password},
    };
    r = snapshot_fields(copy, out, id, fields, sizeof(fields) / sizeof(fields[0]));
    if (r != VAULT_OK) {
        return r;
    }
    if (!vault_layout_format(text, &board->layout)) {
        return VAULT_STORAGE;
    }
    r = vault_index_append_event(copy, out, 'v', id, snapshot_origin, text);
    if (r == VAULT_OK && *board->info) {
        return vault_index_append_guide(copy, out, id, snapshot_origin, board->info,
                                        VAULT_GUIDE_SNAPSHOT);
    }
    return r;
}

/** Write a projected file in replay order. The last protocol must precede
 * the outcome, whose origin is the original uploader, not the snapshot.
 * On failure leave only the attempted prefix in the destination.
 */
static VaultResult snapshot_file(Vault *copy, int out, uint32_t id, const VaultFileState *file) {
    VaultFileSnapshot plan;
    if (!vault_file_snapshot(file, &plan)) {
        return VAULT_OK;
    }
    VaultEntryKind kind = plan.reservation ? VAULT_RESERVATION : VAULT_PUBLICATION;
    VaultResult r = vault_index_append_entry(copy, out, &plan.registration, kind);
    if (r == VAULT_OK && plan.protocol) {
        r = vault_index_append_event(copy, out, 'Q', id, snapshot_origin, plan.protocol);
    }
    if (r == VAULT_OK && plan.outcome) {
        VaultEventOrigin origin = {.actor = plan.registration.publisher, .at = plan.outcome_time};
        r = vault_index_append_event(copy, out, plan.outcome, id, origin, "");
    }
    if (r != VAULT_OK) {
        return r;
    }
    const SnapshotField fields[] = {
        {'O', plan.owner, plan.owner != NULL},
        {'T', "1", plan.ascii},
        {plan.visibility, "", plan.visibility != 0},
    };
    return snapshot_fields(copy, out, id, fields, sizeof(fields) / sizeof(fields[0]));
}

/* Replay into an independent index. Verify the high-water mark and the
 * ordered list of pending uploads before the final sync. Both handles and
 * the output descriptor remain owned by the caller. */
static VaultResult write_snapshot(Vault *source, Vault *copy, int out) {
    copy->quota = (VaultQuota){VAULT_ID_MAX, VAULT_ID_MAX, UINT64_MAX};
    if (!vault_index_write_header(out)) {
        return VAULT_STORAGE;
    }
    for (unsigned i = 0; i < source->catalog.board_count; i++) {
        VaultResult r = snapshot_board(copy, out, i + 1, &source->catalog.boards[i]);
        if (r != VAULT_OK) {
            return r;
        }
    }
    VaultFileRange files = file_range(source, 1, source->last + 1);
    uint32_t id;
    while (next_file_id(source, &files, &id)) {
        VaultResult r = snapshot_file(copy, out, id, vault_index_file(source, id));
        if (r != VAULT_OK) {
            return r;
        }
    }
    if (copy->last != source->last || copy->active.count != source->active.count ||
        memcmp(copy->active.ids, source->active.ids,
               source->active.count * sizeof(source->active.ids[0]))) {
        return VAULT_STORAGE;
    }
    return SYNC(out) ? VAULT_STORAGE : VAULT_OK;
}

/* Copy-only offline snapshot. The caller keeps the complete backup as audit
 * history; file IDs, active reservations, ACLs and the latest state survive. */
VaultResult vault_compact_index(Vault *v, const char *output) {
    int input;
    VaultResult r = vault_index_begin(v, &input);
    if (r != VAULT_OK) {
        return r;
    }
    int out = vault_open_regular(output, O_RDWR | O_CREAT | O_EXCL);
    if (out < 0) {
        CLOSE(input);
        return VAULT_STORAGE;
    }
    Vault *copy = calloc(1, sizeof(*copy));
    r = copy ? write_snapshot(v, copy, out) : VAULT_STORAGE;
    vault_close(copy);
    CLOSE(out);
    CLOSE(input);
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
    const VaultFileState *state = indexed_file(v, file);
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
    const VaultFileState *file = published_file(v, id);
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
    VaultResult result = vault_index_append_event(v, fd, 'Q', copy->id, live_origin(p), "COPY");
    if (result != VAULT_OK || !copy->ascii) {
        return result;
    }
    return vault_index_append_event(v, fd, 'T', copy->id, live_origin(p), "1");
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

/* Under the index lock, check the original uploader before comparing labels.
 * A retry must succeed even when only the reserved outcome slot remains. */
static VaultResult log_upload_protocol(Vault *v, int fd, const Principal *p, uint32_t id,
                                       const char *protocol) {
    const VaultFileState *file = file_slot(v, id);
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
    return vault_index_append_event(v, fd, 'Q', id, live_origin(p), protocol);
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

VaultResult vault_protocol(Vault *v, const Principal *p, uint32_t id,
                           char out[VAULT_PROTOCOL_BYTES + 1]) {
    VaultReader reader;
    VaultResult r = open_reader(v, p, id, 0, &reader);
    if (r == VAULT_OK) {
        const char *protocol = reader.file->protocol;
        snprintf(out, VAULT_PROTOCOL_BYTES + 1, "%s", *protocol ? protocol : "UNKNOWN");
        close_reader(&reader);
    }
    return r;
}
