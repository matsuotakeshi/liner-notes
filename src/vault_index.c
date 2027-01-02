#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault_descriptor.h"
#include "vault_index.h"
#include "vault.h"
#include "config_entry.h"
#include "journal_io.h"
#include "journal_lock.h"
#include "vault_files.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define SEEK _lseeki64
#define STAT _stat64
#define FSTAT _fstat64
#else
#include <unistd.h>
#define SEEK storage_seek
#define STAT stat
#define FSTAT storage_fstat
#endif

static VaultFileState *vault_file(Vault *v, uint32_t id) {
    if (!v->files_db.sql) {
        db_open(&v->files_db, NULL, "", sizeof(VaultFileState));
    }
    return db_at(&v->files_db, id);
}

static VaultEvent *vault_event(Vault *v, uint32_t id) {
    if (!v->events_db.sql) {
        db_open(&v->events_db, NULL, "", sizeof(VaultEvent));
    }
    return db_at(&v->events_db, id);
}

const VaultFileState *vault_index_file(Vault *v, uint32_t id) {
    return vault_file(v, id);
}

const VaultEvent *vault_index_event(Vault *v, uint32_t position) {
    return vault_event(v, position);
}

/** Count before borrowing the destination cell. File lookups can evict previous cells. */
static unsigned active_by_subject(Vault *v, const char *subject) {
    unsigned count = 0;
    for (unsigned i = 0; i < v->active.count; i++) {
        const VaultFileState *file = vault_file(v, v->active.ids[i]);
        if (!strcmp(file->upload.publisher, subject)) {
            count++;
        }
    }
    return count;
}

typedef enum { NEW_RESERVATION, REPLAY_RESERVATION } ReservationCheck;

/** Check the shared slot limits before borrowing a destination row.
 * Replay rejects an impossible roster or journal size before any publisher
 * lookup. Live allocation counts the publisher first, then checks the local
 * event and byte quotas in allocate_file_id().
 */
static int reservation_available(Vault *v, const char *publisher, ReservationCheck check) {
    int has_slot = v->active.count < VAULT_UPLOADS;
    if (check == REPLAY_RESERVATION &&
        (!has_slot ||
         !vault_quota_events(VAULT_ID_MAX, v->event_count, v->active.count, VAULT_UPLOAD_EVENTS))) {
        return 0;
    }
    unsigned owned = active_by_subject(v, publisher);
    return has_slot && owned < VAULT_UPLOADS_PER_SUBJECT;
}

int vault_index_can_reserve(Vault *v, const char *publisher) {
    return reservation_available(v, publisher, NEW_RESERVATION);
}

/* The caller supplies the normalized entry action. Resolve index-wide
 * constraints before borrowing a row. A legacy hide references an existing
 * ID and must not advance the high-water mark. */
static int apply_entry_record(Vault *v, const unsigned char row[VAULT_RECORD_BYTES],
                              VaultEvent *event) {
    VaultEntry entry;
    if (!vault_record_read_entry(row, &entry)) {
        return 0;
    }
    event->file = entry.id;
    int hide = event->action == 'D';
    if (!hide && entry.id <= v->last) {
        return 0;
    }
    if (event->action == 'R' && !reservation_available(v, entry.publisher, REPLAY_RESERVATION)) {
        return 0;
    }
    if (!vault_file_apply_entry(vault_file(v, entry.id), &v->active, &entry, event)) {
        return 0;
    }
    if (!hide) {
        v->last = entry.id;
    }
    return 1;
}

static int apply_file_event(Vault *v, const unsigned char row[VAULT_RECORD_BYTES],
                            VaultEvent *event) {
    if (!vault_record_read_file_event(row, event, v->last)) {
        return 0;
    }
    VaultFileState *file = vault_file(v, event->file);
    return vault_file_apply_event(file, &v->active, event);
}

/** Both state and audit derive from the same durable record. Reject unknown tags
 * before using them as selectors, including the NUL terminator of a tag list.
 */
static int apply_record(Vault *v, const unsigned char row[VAULT_RECORD_BYTES]) {
    unsigned char tag = vault_record_action(row);
    if (!tag || v->event_count >= VAULT_ID_MAX ||
        (v->catalog.guide.board && tag != 'j' && tag != 'k')) {
        return 0;
    }
    VaultEvent event = {0};
    event.action = (char)tag;
    event.sequence = v->event_count + 1;
    int ok;
    if (strchr("ADR", tag)) {
        ok = apply_entry_record(v, row, &event);
    } else if (strchr("Bnoijkpv", tag)) {
        ok = vault_catalog_apply_event(&v->catalog, row, &event);
    } else {
        ok = apply_file_event(v, row, &event);
    }
    if (!ok || !vault_quota_events(VAULT_ID_MAX, v->event_count, v->active.count, 1)) {
        return 0;
    }
    *vault_event(v, v->event_count++) = event;
    return 1;
}

/* Live appends and incremental replay share one cursor. Never advance it
 * past a record that failed to update the cache and audit history. */
static int accept_index_record(Vault *v, const unsigned char row[VAULT_RECORD_BYTES]) {
    if (!apply_record(v, row)) {
        return 0;
    }
    v->loaded += VAULT_RECORD_BYTES;
    return 1;
}

/* Borrow a newly opened, locked index. A failed replay can leave the cache
 * partially updated, so the owner must retire the handle on any failure. */
static int reload_locked_index(Vault *v, int fd) {
    struct STAT st;
    unsigned char header[VAULT_HEADER_BYTES];
    unsigned char row[VAULT_RECORD_BYTES];
    if (FSTAT(fd, &st) || !vault_index_size_valid(st.st_size) || st.st_size < v->loaded ||
        !journal_read_exact(fd, header, sizeof(header)) ||
        memcmp(header, VAULT_INDEX_MAGIC, sizeof(header))) {
        return 0;
    }
    if (!v->loaded) {
        v->loaded = VAULT_HEADER_BYTES;
    }
    if (SEEK(fd, v->loaded, SEEK_SET) < 0) {
        return 0;
    }
    while (v->loaded < st.st_size) {
        if (!journal_read_exact(fd, row, VAULT_RECORD_BYTES) || !accept_index_record(v, row)) {
            return 0;
        }
    }
    return !v->catalog.guide.board;
}

/* Borrow fd on every path. Only replay can leave partially updated cells. */
static VaultResult lock_and_reload(Vault *v, int fd) {
    if (!journal_try_lock(fd)) {
        return VAULT_BUSY;
    }
    if (!reload_locked_index(v, fd)) {
        v->broken = 1;
        return VAULT_STORAGE;
    }
    return VAULT_OK;
}

/* Reload only committed additions under the same cross-process lock used by
 * local administration. No account-store lock is held inside this library. */
VaultResult vault_index_begin(Vault *v, int *out) {
    if (!v || v->broken) {
        return VAULT_STORAGE;
    }
    char p[VAULT_PATH_CAPACITY];
    if (!vault_index_path(v->root, p)) {
        return VAULT_STORAGE;
    }
    int fd = vault_open_regular(p, O_RDWR);
    if (fd < 0) {
        return VAULT_STORAGE;
    }
    VaultResult result = lock_and_reload(v, fd);
    if (result != VAULT_OK) {
        vault_close_fd(fd);
        return result;
    }
    *out = fd;
    return VAULT_OK;
}

int vault_index_write_header(int fd) {
    const unsigned char header[] = VAULT_INDEX_MAGIC;
    return journal_write_exact(fd, header, VAULT_HEADER_BYTES);
}

VaultResult vault_init(const char *directory) {
    VaultResult result = vault_prepare_root(directory, VAULT_ROOT_INITIALIZE);
    if (result != VAULT_OK) {
        return result;
    }
    char p[VAULT_PATH_CAPACITY];
    if (!vault_index_path(directory, p)) {
        return VAULT_STORAGE;
    }
    int fd = vault_open_regular(p, O_RDWR | O_CREAT | O_EXCL);
    int created = fd >= 0;
    if (created) {
        int ok = vault_index_write_header(fd) && !vault_sync_fd(fd);
        vault_close_fd(fd);
        if (!ok) {
            return VAULT_STORAGE;
        }
    }

    Vault *v = NULL;
    VaultResult r = vault_open(directory, &v);
    if (r != VAULT_OK) {
        /* The existing-index path has always reported a generic storage error. */
        return created ? r : VAULT_STORAGE;
    }
    if (created && !vault_sync_root(v->root)) {
        r = VAULT_STORAGE;
    }
    vault_close(v);
    return r;
}

static int load_limits(Vault *v) {
    v->quota = (VaultQuota){VAULT_MAX_FILES, VAULT_MAX_EVENTS, VAULT_TOTAL_BYTES};
    char path[VAULT_PATH_CAPACITY];
    snprintf(path, sizeof(path), "%s/limits.conf", v->root);
    int fd = vault_open_regular(path, O_RDONLY);
    if (fd < 0) {
        return errno == ENOENT;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) {
        vault_close_fd(fd);
        return 0;
    }
    char line[160];
    unsigned seen = 0;
    int ok = 1;
    while (config_next_entry(f, line, sizeof(line), &ok)) {
        if (!vault_quota_apply(line, &v->quota, &seen)) {
            ok = 0;
            break;
        }
    }
    fclose(f);
    return ok;
}

VaultResult vault_open(const char *directory, Vault **out) {
    *out = NULL;
    VaultResult result = vault_prepare_root(directory, VAULT_ROOT_OPEN);
    if (result != VAULT_OK) {
        return result;
    }
    Vault *v = calloc(1, sizeof(*v));
    if (!v) {
        return VAULT_STORAGE;
    }
    strcpy(v->root, directory);
    if (!load_limits(v)) {
        vault_close(v);
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r != VAULT_OK) {
        vault_close(v);
        return r;
    }
    vault_close_fd(fd);
    *out = v;
    return VAULT_OK;
}

void vault_set_guard(Vault *v, int (*guard)(void *), void *context) {
    if (v) {
        v->guard = (VaultPayloadGuard){guard, context};
    }
}

void vault_close(Vault *v) {
    if (v) {
        db_close(&v->files_db);
        db_close(&v->events_db);
        free(v);
    }
}

uint32_t vault_last_id(Vault *v) {
    return v ? v->last : 0;
}

/* Under the index lock each active upload already owns one terminal slot.
 * Replayed records obey the format limit, not this configurable write quota. */
int vault_index_has_room(const Vault *v, size_t additional) {
    return vault_quota_events(v->quota.events, v->event_count, v->active.count, additional);
}

static VaultResult write_record(Vault *v, int fd, unsigned char row[VAULT_RECORD_BYTES]) {
    if (!vault_guard_allows(&v->guard)) {
        return VAULT_DENIED;
    }
    if (!vault_index_has_room(v, vault_record_slots(row, v->active.count))) {
        return VAULT_LIMIT;
    }
    if (!vault_record_seal(row) || SEEK(fd, 0, SEEK_END) < 0 ||
        !journal_write_exact(fd, row, VAULT_RECORD_BYTES) || vault_sync_fd(fd) ||
        !accept_index_record(v, row)) {
        v->broken = 1;
        return VAULT_STORAGE;
    }
    return VAULT_OK;
}

VaultResult vault_index_append_entry(Vault *v, int fd, const VaultEntry *entry,
                                     VaultEntryKind kind) {
    unsigned char row[VAULT_RECORD_BYTES];
    vault_record_entry(row, entry, kind);
    return write_record(v, fd, row);
}

/** Append one validated event under the caller's index lock.
 * Live and offline callers supply different actors and timestamps. Both paths
 * use the index writer for guard checks, space reservation, sync and replay.
 */
VaultResult vault_index_append_event(Vault *v, int fd, char kind, uint32_t id,
                                     VaultEventOrigin origin, const char *text) {
    VaultEvent e = {0};
    e.action = kind;
    e.file = id;
    e.at = origin.at;
    snprintf(e.actor, sizeof(e.actor), "%s", origin.actor);
    snprintf(e.after, sizeof(e.after), "%s", text);
    unsigned char row[VAULT_RECORD_BYTES];
    vault_record_event(row, &e);
    return write_record(v, fd, row);
}

/** Write the length, fragments and commit in order under one lock and timestamp.
 * The caller handles a failed partial write. No further events may follow it.
 */
static VaultResult write_guide(Vault *v, int fd, uint32_t id, VaultEventOrigin origin,
                               const char *value, VaultGuideFormat format) {
    size_t length = strlen(value);
    char text[VAULT_GUIDE_LIVE_BYTES + 1];
    snprintf(text, sizeof(text), "%zu", length);
    VaultResult r = vault_index_append_event(v, fd, 'i', id, origin, text);
    for (size_t pos = 0; r == VAULT_OK && pos < length;) {
        size_t size = vault_guide_fragment(value + pos, length - pos, format);
        if (!size) {
            return VAULT_STORAGE;
        }
        memcpy(text, value + pos, size);
        text[size] = 0;
        r = vault_index_append_event(v, fd, 'j', id, origin, text);
        pos += size;
    }
    return r == VAULT_OK ? vault_index_append_event(v, fd, 'k', id, origin, "") : r;
}

VaultResult vault_index_append_guide(Vault *v, int fd, uint32_t id, VaultEventOrigin origin,
                                     const char *value, VaultGuideFormat format) {
    VaultResult result = write_guide(v, fd, id, origin, value, format);
    if (result != VAULT_OK && format == VAULT_GUIDE_LIVE) {
        /* A guard or quota can reject a fragment after the length was written.
         * Retire the live handle on any failure. Offline copies are discarded. */
        v->broken = 1;
    }
    return result;
}

VaultFileRange vault_index_range(const Vault *v, uint32_t first, uint32_t end) {
    /* A sparse pass needs at most one event and one file lookup per record.
     * Dense ranges can read the files directly, without touching the audit. */
    int sparse = first < end && v->event_count < (end - first) / 2;
    return (VaultFileRange){.first = first, .end = end, .sparse = sparse};
}

int vault_index_next_id(Vault *v, VaultFileRange *range, uint32_t *id) {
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
