/** @file
 * @brief Read-only vault operations under the journal lock.
 *
 * Pages project the index alone. Direct reads also open the payload after
 * the same visibility check. Return copies before releasing the lock.
 */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault.h"
#include "vault_lookup.h"
#include "vault_board_view.h"
#include "vault_access.h"
#include "vault_filter.h"
#include "vault_files.h"
#include "vault_payload.h"
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#else
#include <unistd.h>
#define CLOSE storage_close
#endif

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
/* Page boundaries are numeric even when the iterator skips unassigned IDs.
 * The endpoint never exceeds last + 1 unless the range is already empty. */
static VaultFileRange page_file_range(const Vault *v, uint32_t start) {
    uint32_t available = start <= v->last ? v->last - start + 1 : 0;
    uint32_t span = available < VAULT_SCAN_IDS ? available : VAULT_SCAN_IDS;
    return vault_index_range(v, start, start + span);
}

/* For a reader with CAP_VAULT_READ, missing and inaccessible files look alike. */
static const VaultFileState *visible_file(Vault *v, const Principal *p, uint32_t id) {
    const VaultFileState *file = vault_lookup_published(v, id);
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
    while (vault_index_next_id(v, range, &id)) {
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
    VaultFileRange earlier = vault_index_range(v, 1, start);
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
    VaultFileRange later = vault_index_range(v, page.end, v->last + 1);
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
    VaultResult r = vault_lookup_begin(v, id, vault_capable(p, CAP_VAULT_READ), &reader->index_fd);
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
