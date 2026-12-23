#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "config_entry.h"
#include "hex_lower.h"
#include "vault_record.h"
#include "vault_catalog.h"
#include "vault_file_state.h"
#include "runtime_limits.h"
#include "vault.h"
#include "vault_filter.h"
#include "vault_paths.h"
#include "store_limits.h"
#include "db_index.h"
#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "board_password.h"
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include "journal_lock.h"
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <direct.h>
#define READ _read
#define WRITE _write
#define CLOSE _close
#define SYNC _commit
#define SEEK _lseeki64
#define STAT _stat64
#define FSTAT _fstat64
#define MKDIR(p) _mkdir(p)
#define REGULAR(m) (((m) & _S_IFMT) == _S_IFREG)
#define DIRECTORY(m) (((m) & _S_IFMT) == _S_IFDIR)
#else
#include <unistd.h>
#define READ storage_read
#define WRITE storage_write
#define CLOSE storage_close
#define SYNC storage_sync
#define SEEK storage_seek
#define STAT stat
#define FSTAT storage_fstat
#define MKDIR(p) mkdir(p, 0700)
#define REGULAR(m) S_ISREG(m)
#define DIRECTORY(m) S_ISDIR(m)
#endif
_Static_assert(sizeof(((VaultBoard *)0)->display) == VAULT_BOARD_DISPLAY_BYTES + 1,
               "board display size");
_Static_assert(sizeof(((VaultBoard *)0)->sigop) == VAULT_BOARD_SIGOP_BYTES + 1, "board SIGOP size");
_Static_assert(sizeof(((VaultBoard *)0)->info) == VAULT_GUIDE_BYTES + 1, "board guide size");
struct Vault {
    char root[VAULT_ROOT_CAPACITY];
    uint32_t last;
    VaultCatalog catalog;
    int (*guard)(void *);
    void *guard_context;
    int64_t loaded;
    int broken;
    uint32_t event_count;
    DbIndex events_db;
    DbIndex files_db;
    VaultActiveUploads active;
    VaultQuota quota;
};
static VaultFileState *vault_file(Vault *v, uint32_t id) {
    if (!v->files_db.sql)
        db_open(&v->files_db, NULL, "", sizeof(VaultFileState));
    return db_at(&v->files_db, id);
}
static VaultEvent *vault_event(Vault *v, uint32_t id) {
    if (!v->events_db.sql)
        db_open(&v->events_db, NULL, "", sizeof(VaultEvent));
    return db_at(&v->events_db, id);
}
void vault_hex(const unsigned char hash[32], char text[65]) {
    hex_lower_encode(text, hash, 32);
}
const char *vault_result_name(VaultResult r) {
    static const char *names[] = {"OK",   "DENIED",  "NOT_FOUND", "INVALID",
                                  "BUSY", "STORAGE", "LIMIT"};
    return r <= VAULT_LIMIT ? names[r] : "STORAGE";
}
static int regular_open(const char *p, int flags) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(p);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        errno = EINVAL;
        return -1;
    }
    int fd = _open(p, flags | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    size_t plen = strlen(p);
    size_t len = sizeof(VAULT_INDEX_NAME) - 1;
    int fd = plen >= len && !strcmp(p + plen - len, VAULT_INDEX_NAME)
                 ? storage_open(p, flags | O_NOFOLLOW | O_NONBLOCK, 0600)
                 : open(p, flags | O_NOFOLLOW | O_NONBLOCK, 0600);
#endif
    struct STAT st;
    if (fd >= 0 && (FSTAT(fd, &st) || !REGULAR(st.st_mode))) {
        CLOSE(fd);
        errno = EINVAL;
        return -1;
    }
    return fd;
}

/* Borrow an open payload descriptor. Keep the full size until the caller
 * has checked its own limit. Finalization distinguishes bad data from I/O. */
static VaultResult measure_payload(int fd, uint64_t *size) {
    struct STAT st;
    if (FSTAT(fd, &st)) {
        return VAULT_STORAGE;
    }
    if (st.st_size < 0) {
        return VAULT_INVALID;
    }
    *size = (uint64_t)st.st_size;
    return VAULT_OK;
}

/* Keep a bad length distinct from a failed measurement for upload finish.
 * Readers of already published files treat both as storage failures. */
static VaultResult check_payload_length(int fd, uint32_t expected) {
    uint64_t size;
    VaultResult result = measure_payload(fd, &size);
    if (result != VAULT_OK) {
        return result;
    }
    return size == expected ? VAULT_OK : VAULT_INVALID;
}

/* Open only an authorized numbered payload. The caller owns the descriptor.
 * Reads and restores check the indexed length immediately. Copies must instead
 * detect a length mismatch during their guarded stream into the new file. */
static int open_payload(Vault *v, uint32_t id, const uint32_t *expected_size) {
    char name[VAULT_PATH_CAPACITY];
    if (!vault_payload_path(v->root, id, VAULT_BIN, name)) {
        return -1;
    }
    int fd = regular_open(name, O_RDONLY);
    if (fd >= 0 && expected_size && check_payload_length(fd, *expected_size) != VAULT_OK) {
        CLOSE(fd);
        return -1;
    }
    return fd;
}

static int io_all(int fd, unsigned char *buf, size_t n, int write_mode) {
    while (n) {
        int k = write_mode ? (int)WRITE(fd, buf, (unsigned)n) : (int)READ(fd, buf, (unsigned)n);
        if (k <= 0)
            return 0;
        buf += k;
        n -= (size_t)k;
    }
    return 1;
}
static int dir_sync(Vault *v) {
#ifdef _WIN32
    (void)v;
    return 1;
#else
    int fd = open(v->root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    int ok = storage_sync(fd) == 0;
    storage_close(fd);
    return ok;
#endif
}
static int root_ok(const char *p) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
           !(a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;
    return !lstat(p, &st) && S_ISDIR(st.st_mode);
#endif
}
static int allowed(const Principal *p, unsigned cap) {
    return p && vault_text_valid(p->subject, VAULT_PUBLISHER_BYTES, 0) &&
           (p->capabilities & cap) == cap;
}

/* Only operations with an explicit management alternative use this gate.
 * Members need every requested bit. Board and publisher checks follow under lock. */
static int allowed_or_manager(const Principal *p, unsigned required) {
    return allowed(p, required) || allowed(p, CAP_VAULT_MANAGE);
}

static int is_board_sigop(const VaultCatalogBoard *board, const Principal *p) {
    return *board->sigop && !strcmp(board->sigop, p->subject);
}

/* For a resolved board only its own path can grant authority. Delegating a
 * SIGOP starts at the parent. With no parent (-1), only global managers qualify. */
static int board_manage_at(const Vault *v, const Principal *p, int index) {
    if (allowed(p, CAP_VAULT_MANAGE)) {
        return 1;
    }
    if (!allowed(p, CAP_VAULT_READ)) {
        return 0;
    }
    for (; index >= 0; index = vault_catalog_parent(&v->catalog, (unsigned)index)) {
        if (is_board_sigop(&v->catalog.boards[index], p)) {
            return 1;
        }
    }
    return 0;
}

/* Only a failed exact lookup may fall back to an ancestor for delegation.
 * This never resolves a destination for an upload or a copy. */
static int manages_missing_board(const Vault *v, const Principal *p, const char *name) {
    int scope = v->catalog.board_count ? vault_catalog_ancestor(&v->catalog, name) : -1;
    return board_manage_at(v, p, scope);
}

/* The exact index must refer to this name under the current lock. */
static int manages_category(const Vault *v, const Principal *p, const char *name, int index) {
    return index < 0 ? manages_missing_board(v, p, name) : board_manage_at(v, p, index);
}

static int board_manage(const Vault *v, const Principal *p, const char *name) {
    return manages_category(v, p, name, vault_catalog_index(&v->catalog, name));
}

/* Check a non-manager's full read path. Grants use the stable catalog index,
 * never the sorted page position. */
static int board_path_readable(const Vault *v, const Principal *p, unsigned index) {
    const VaultCatalogBoard *board = &v->catalog.boards[index];
    for (;;) {
        if (!vault_acl_allows(&board->policy.read_acl, p) ||
            (board->revision && p->vault_grants[index + 1] != board->revision)) {
            return 0;
        }
        if (!*board->policy.name) {
            return 1;
        }
        int parent = vault_catalog_parent(&v->catalog, index);
        if (parent < 0) {
            return 0;
        }
        index = (unsigned)parent;
        board = &v->catalog.boards[index];
    }
}

/* A decision belongs to one resolved board and one principal under the
 * journal lock. Do not cache it in the shared catalog or across requests. */
typedef enum {
    BOARD_UNCHECKED,
    BOARD_NOT_MANAGER, /* Delegation checked, read path still unknown. */
    BOARD_HIDDEN,
    BOARD_READER,
    BOARD_MANAGER
} BoardAccess;

static BoardAccess board_read_access(const Vault *v, const Principal *p, unsigned index) {
    if (board_manage_at(v, p, (int)index)) {
        return BOARD_MANAGER;
    }
    return board_path_readable(v, p, index) ? BOARD_READER : BOARD_HIDDEN;
}

/* Direct uploads check the menu before delegation. A listing already knows
 * read access. Property edits may know only that the publisher is not a manager.
 * None of these board checks replaces the operation's capability gate. */
static int board_upload_at(const Vault *v, const Principal *p, unsigned index, BoardAccess access) {
    const VaultCatalogBoard *board = &v->catalog.boards[index];
    if (board->layout.menu || access == BOARD_HIDDEN) {
        return 0;
    }
    if (access == BOARD_MANAGER ||
        (access == BOARD_UNCHECKED && board_manage_at(v, p, (int)index))) {
        return 1;
    }
    return vault_acl_allows(&board->policy.upload_acl, p) &&
           (access == BOARD_READER || board_path_readable(v, p, index));
}

typedef struct {
    const char *name; /* NULL when hiding, "" for the root. */
    int index;        /* -1 when no catalog lookup is needed. */
} FileDestination;

/* Resolve once under the journal lock. Each caller determines when a missing
 * destination takes precedence over a missing or hidden source file. */
static int resolve_destination(const Vault *v, const char *name, FileDestination *dest) {
    dest->name = name;
    dest->index = -1;
    if (!name || !v->catalog.board_count) {
        return 1;
    }
    dest->index = vault_catalog_index(&v->catalog, name);
    return dest->index >= 0;
}

/* Live uploads and copies require a writable, non-menu destination.
 * Administrative import and recategorization only require resolution here. */
static int accepts_upload(const Vault *v, const Principal *p, const FileDestination *dest,
                          BoardAccess access) {
    return !v->catalog.board_count ||
           (dest->index >= 0 && board_upload_at(v, p, (unsigned)dest->index, access));
}

typedef enum { CHECK_READ, CHECK_UPLOAD } BoardRequirement;

/* A file or reservation can predate its board catalog. For this existing
 * record only, a missing name can fall under delegated management. Never
 * apply that exception to a new upload or copy. The stored name is non-NULL. */
static int existing_file_access(const Vault *v, const Principal *p, const char *name,
                                BoardRequirement requirement) {
    FileDestination dest;
    if (!resolve_destination(v, name, &dest)) {
        return manages_missing_board(v, p, name);
    }
    if (requirement == CHECK_UPLOAD) {
        return accepts_upload(v, p, &dest, BOARD_UNCHECKED);
    }
    return dest.index < 0 || board_read_access(v, p, (unsigned)dest.index) != BOARD_HIDDEN;
}

static uint64_t timestamp(void) {
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now : 0;
}

/* Copy preflights the entry, its protocol and a possible ASCII flag. */
enum { IMPORT_EVENTS = 1, COPY_EVENTS = 3 };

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
    } else if (tag == 'B') {
        ok = !vault_record_id(row) && vault_record_read_event(row, &event, 240) &&
             vault_catalog_apply_policy(&v->catalog, event.after);
    } else if (strchr("noijkpv", tag)) {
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
/* Borrow a newly opened, locked index. A failed replay can leave the cache
 * partially updated, so the owner must retire the handle on any failure. */
static int reload_locked_index(Vault *v, int fd) {
    struct STAT st;
    unsigned char header[VAULT_HEADER_BYTES];
    unsigned char row[VAULT_RECORD_BYTES];
    if (FSTAT(fd, &st) || !vault_index_size_valid(st.st_size) || st.st_size < v->loaded ||
        !io_all(fd, header, sizeof(header), 0) ||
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
        if (!io_all(fd, row, VAULT_RECORD_BYTES, 0) || !apply_record(v, row)) {
            return 0;
        }
        v->loaded += VAULT_RECORD_BYTES;
    }
    return !v->catalog.guide.board;
}

/* Reload only committed additions under the same cross-process lock used by
 * local administration. No account-store lock is held inside this library. */
static VaultResult begin(Vault *v, int *out) {
    if (!v || v->broken) {
        return VAULT_STORAGE;
    }
    char p[VAULT_PATH_CAPACITY];
    if (!vault_index_path(v->root, p)) {
        return VAULT_STORAGE;
    }
    int fd = regular_open(p, O_RDWR);
    if (fd < 0) {
        return VAULT_STORAGE;
    }
    if (!journal_try_lock(fd)) {
        CLOSE(fd);
        return VAULT_BUSY;
    }
    if (!reload_locked_index(v, fd)) {
        v->broken = 1;
        CLOSE(fd);
        return VAULT_STORAGE;
    }
    *out = fd;
    return VAULT_OK;
}

static int write_index_header(int fd) {
    unsigned char header[] = VAULT_INDEX_MAGIC;
    return io_all(fd, header, VAULT_HEADER_BYTES, 1);
}

VaultResult vault_init(const char *directory) {
    if (!directory || strlen(directory) >= VAULT_ROOT_CAPACITY) {
        return VAULT_INVALID;
    }
    if (MKDIR(directory) && errno != EEXIST)
        return VAULT_STORAGE;
    if (!root_ok(directory))
        return VAULT_INVALID;
    char p[VAULT_PATH_CAPACITY];
    if (!vault_index_path(directory, p)) {
        return VAULT_STORAGE;
    }
    int fd = regular_open(p, O_RDWR | O_CREAT | O_EXCL);
    int created = fd >= 0;
    if (created) {
        int ok = write_index_header(fd) && !SYNC(fd);
        CLOSE(fd);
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
    if (created && !dir_sync(v)) {
        r = VAULT_STORAGE;
    }
    vault_close(v);
    return r;
}

static int load_limits(Vault *v) {
    v->quota = (VaultQuota){VAULT_MAX_FILES, VAULT_MAX_EVENTS, VAULT_TOTAL_BYTES};
    char path[VAULT_PATH_CAPACITY];
    snprintf(path, sizeof(path), "%s/limits.conf", v->root);
    int fd = regular_open(path, O_RDONLY);
    if (fd < 0) {
        return errno == ENOENT;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) {
        CLOSE(fd);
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
    struct STAT st;
    if (!directory || strlen(directory) >= VAULT_ROOT_CAPACITY || STAT(directory, &st) ||
        !DIRECTORY(st.st_mode) || !root_ok(directory)) {
        return VAULT_INVALID;
    }
    Vault *v = calloc(1, sizeof(*v));
    if (!v)
        return VAULT_STORAGE;
    strcpy(v->root, directory);
    if (!load_limits(v)) {
        vault_close(v);
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        vault_close(v);
        return r;
    }
    CLOSE(fd);
    *out = v;
    return VAULT_OK;
}
void vault_set_guard(Vault *v, int (*guard)(void *), void *context) {
    if (v) {
        v->guard = guard;
        v->guard_context = context;
    }
}
static int authorized(Vault *v) {
    return !v->guard || v->guard(v->guard_context);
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
static int event_room(const Vault *v, size_t additional) {
    return vault_quota_events(v->quota.events, v->event_count, v->active.count, additional);
}

static VaultResult write_record(Vault *v, int fd, unsigned char row[VAULT_RECORD_BYTES]) {
    if (!authorized(v)) {
        return VAULT_DENIED;
    }
    if (!event_room(v, vault_record_slots(row, v->active.count))) {
        return VAULT_LIMIT;
    }
    if (!vault_record_seal(row) || SEEK(fd, 0, SEEK_END) < 0 ||
        !io_all(fd, row, VAULT_RECORD_BYTES, 1) || SYNC(fd) || !apply_record(v, row)) {
        v->broken = 1;
        return VAULT_STORAGE;
    }
    v->loaded += VAULT_RECORD_BYTES;
    return VAULT_OK;
}

/* Keep the actor and timestamp together. The actor is borrowed only for
 * this write or one group of guide fragments, never retained in the index. */
typedef struct {
    const char *actor;
    uint64_t at;
} EventOrigin;

static EventOrigin live_origin(const Principal *p) {
    return (EventOrigin){.actor = p->subject, .at = timestamp()};
}

/* Synthetic metadata in a compact index. Upload outcomes keep their uploader. */
static const EventOrigin snapshot_origin = {.actor = "snapshot", .at = 0};

/** Append one validated event under the caller's index lock.
 * Live and offline callers supply different actors and timestamps. Both paths
 * use write_record for authorization, space reservation, sync and replay.
 */
static VaultResult write_event(Vault *v, int fd, char kind, uint32_t id, EventOrigin origin,
                               const char *text) {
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

typedef enum { RESOLVE_TARGET, REQUIRE_UPLOAD } DestinationRule;

typedef struct {
    int index_fd;
    FileDestination target;
} LockedDestination;

/** Refresh and resolve the target under one index lock. Only a successful
 * caller owns index_fd and must close it after using the target. Import and
 * category changes check management separately. Copy checks its source first.
 */
static VaultResult lock_destination(Vault *v, const Principal *p, const char *name,
                                    DestinationRule rule, LockedDestination *locked) {
    VaultResult result = begin(v, &locked->index_fd);
    if (result != VAULT_OK) {
        return result;
    }
    if (!resolve_destination(v, name, &locked->target)) {
        result = rule == REQUIRE_UPLOAD ? VAULT_DENIED : VAULT_INVALID;
    } else if (rule == REQUIRE_UPLOAD && !accepts_upload(v, p, &locked->target, BOARD_UNCHECKED)) {
        result = VAULT_DENIED;
    }
    if (result != VAULT_OK) {
        CLOSE(locked->index_fd);
    }
    return result;
}

VaultResult vault_board_check(Vault *v, const Principal *p, const char *category) {
    if (!allowed(p, CAP_VAULT_UPLOAD) || !allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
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

/* The list and the detail view share only these fields. The unnamed board
 * exists before the first board policy is stored. Both callers clear out first. */
static void board_summary(const VaultCatalogBoard *board, VaultBoard *out) {
    if (!board) {
        strcpy(out->read, "member");
        strcpy(out->upload, "member");
        return;
    }
    strcpy(out->name, board->policy.name);
    strcpy(out->read, board->policy.read);
    strcpy(out->upload, board->policy.upload);
    strcpy(out->display, board->display);
}

/* Under the journal lock, reveal a missing name in a configured catalog
 * only to its managers. Never return an ancestor's details for that name. */
static VaultResult board_detail(const Vault *v, const Principal *p, const char *name,
                                VaultBoard *out) {
    int index = vault_catalog_index(&v->catalog, name);
    memset(out, 0, sizeof(*out));
    if (index < 0) {
        if (!v->catalog.board_count && !*name) {
            board_summary(NULL, out);
            return VAULT_OK;
        }
        int visible = !v->catalog.board_count || manages_missing_board(v, p, name);
        return visible ? VAULT_NOT_FOUND : VAULT_DENIED;
    }
    BoardAccess access = board_read_access(v, p, (unsigned)index);
    if (access == BOARD_HIDDEN) {
        return VAULT_DENIED;
    }
    const VaultCatalogBoard *board = &v->catalog.boards[index];
    board_summary(board, out);
    strcpy(out->info, board->info);
    strcpy(out->sigop, board->sigop);
    out->can_manage = access == BOARD_MANAGER;
    out->menu = board->layout.menu;
    out->order = board->layout.order;
    out->keep = board->layout.keep;
    out->locked = board->revision != 0;
    return VAULT_OK;
}

VaultResult vault_board_get(Vault *v, const Principal *p, const char *name, VaultBoard *out) {
    if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_board_path_valid(name)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r == VAULT_OK) {
        r = board_detail(v, p, name, out);
        CLOSE(fd);
    }
    return r;
}

VaultResult vault_board_set(Vault *v, const Principal *p, const char *name, const char *read,
                            const char *upload) {
    if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_board_path_valid(name) || strlen(read) > 64 || strlen(upload) > 64) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    /* Check the same serialized policy that replay will consume. An unchanged
     * policy still requires management rights but no write authorization. */
    EventOrigin origin = live_origin(p);
    char text[241];
    vault_policy_format(text, name, read, upload);
    VaultPolicyTarget target;
    if (!board_manage(v, p, name)) {
        r = VAULT_DENIED;
    } else if (!vault_catalog_target(&v->catalog, text, &target)) {
        r = VAULT_INVALID;
    } else if (target.index < 0 || strcmp(v->catalog.boards[target.index].policy.read, read) ||
               strcmp(v->catalog.boards[target.index].policy.upload, upload)) {
        r = write_event(v, fd, 'B', 0, origin, text);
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
    if (!allowed(p, capability)) {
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
    return begin(v, fd);
}

VaultResult vault_boards(Vault *v, const Principal *p, uint32_t cursor,
                         VaultBoard out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    int fd;
    VaultResult r = begin_page(v, p, PAGE_BOARDS, cursor, NULL, count, next, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    if (!v->catalog.board_count) {
        if (!cursor) {
            memset(out, 0, sizeof(*out));
            board_summary(NULL, out);
            out->can_upload = allowed(p, CAP_VAULT_UPLOAD);
            *count = 1;
        }
    } else {
        const unsigned *order = vault_catalog_order(&v->catalog);
        unsigned i = cursor ? cursor - 1 : 0;
        for (; i < v->catalog.board_count && *count < VAULT_PAGE_ENTRIES; i++) {
            unsigned index = order[i];
            BoardAccess access = board_read_access(v, p, index);
            if (access == BOARD_HIDDEN) {
                continue;
            }
            VaultBoard *b = &out[(*count)++];
            memset(b, 0, sizeof(*b));
            board_summary(&v->catalog.boards[index], b);
            b->can_upload = allowed(p, CAP_VAULT_UPLOAD) && board_upload_at(v, p, index, access);
        }
        *next = i < v->catalog.board_count ? i + 1 : 0;
    }
    CLOSE(fd);
    return VAULT_OK;
}
static VaultResult append(Vault *v, int fd, const VaultEntry *e, VaultEntryKind kind) {
    unsigned char row[VAULT_RECORD_BYTES];
    vault_record_entry(row, e, kind);
    return write_record(v, fd, row);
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
        const VaultEvent *event = vault_event(v, range->event);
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
    return id && id <= v->last ? vault_file(v, id) : NULL;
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
    if (!file || !existing_file_access(v, p, file->entry.category, CHECK_READ)) {
        return NULL;
    }
    return file;
}

static const VaultEntry *visible_entry(Vault *v, const Principal *p, uint32_t id) {
    const VaultFileState *file = visible_file(v, p, id);
    return file ? &file->entry : NULL;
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
    uint32_t id;
    while (next_file_id(v, &page, &id)) {
        const VaultEntry *entry = visible_entry(v, p, id);
        if (entry && vault_filter_matches(filter, entry, v->catalog.board_count != 0)) {
            out[(*count)++] = *entry;
            if (*count == VAULT_PAGE_ENTRIES) {
                resume = id + 1;
                break;
            }
        }
    }
    *next = resume <= v->last ? resume : 0;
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

typedef enum { PAYLOAD_IMPORT, PAYLOAD_COPY, PAYLOAD_RESTORE, PAYLOAD_UPLOAD } PayloadOperation;

/** Stream the expected bytes through SHA-256 under the vault lock. Only a copy
 * or restore rechecks the operation guard per block. Import and copy write to
 * a newly opened target. Upload completion relies on its prior file size check.
 * Descriptors are borrowed. The caller checks the result before syncing or
 * publishing anything and closes the descriptors on every exit.
 */
static int payload_digest(Vault *v, PayloadOperation operation, int source, int target,
                          uint32_t remaining, unsigned char sum[32]) {
    int guarded = operation == PAYLOAD_COPY || operation == PAYLOAD_RESTORE;
    int writing = operation == PAYLOAD_IMPORT || operation == PAYLOAD_COPY;
    EVP_MD_CTX *hash = EVP_MD_CTX_new();
    int ok = hash && EVP_DigestInit_ex(hash, EVP_sha256(), NULL) == 1;
    unsigned char bytes[8192];
    while (ok && remaining) {
        size_t n = remaining > sizeof(bytes) ? sizeof(bytes) : remaining;
        ok = (!guarded || authorized(v)) && io_all(source, bytes, n, 0) &&
             (!writing || io_all(target, bytes, n, 1)) && EVP_DigestUpdate(hash, bytes, n) == 1;
        remaining -= (uint32_t)n;
    }
    if (ok && operation != PAYLOAD_UPLOAD) {
        ok = READ(source, bytes, 1) == 0;
    }
    if (ok) {
        unsigned length = 0;
        ok = EVP_DigestFinal_ex(hash, sum, &length) == 1 && length == 32;
    }
    EVP_MD_CTX_free(hash);
    return ok;
}

/** Copy and restore check stored data. Only an upload can reject a mismatch
 * as bad input. An I/O or digest failure is always a storage error. */
static VaultResult check_payload(Vault *v, PayloadOperation operation, int source, int target,
                                 uint32_t size, const unsigned char expected[32]) {
    unsigned char actual[32];
    if (!payload_digest(v, operation, source, target, size, actual)) {
        return VAULT_STORAGE;
    }
    if (memcmp(actual, expected, sizeof(actual))) {
        return operation == PAYLOAD_UPLOAD ? VAULT_INVALID : VAULT_STORAGE;
    }
    return VAULT_OK;
}

static int valid_file_id(uint32_t id) {
    return id && id <= VAULT_ID_MAX;
}

/* Apply the operation's capability check before reporting an invalid ID.
 * Only success hands the caller a locked index for board and owner checks. */
static VaultResult begin_file(Vault *v, uint32_t id, int permitted, int *fd) {
    if (!permitted) {
        return VAULT_DENIED;
    }
    if (!valid_file_id(id)) {
        return VAULT_INVALID;
    }
    return begin(v, fd);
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
    } else if (!board_manage(v, p, file->entry.category)) {
        r = VAULT_DENIED;
    } else if (file->hidden) {
        /* The payload guard can run between blocks. Do not borrow across it. */
        uint32_t size = file->entry.size;
        unsigned char expected[32];
        memcpy(expected, file->entry.sha256, sizeof(expected));
        int blob = open_payload(v, id, &size);
        r = VAULT_STORAGE;
        if (blob >= 0) {
            r = check_payload(v, PAYLOAD_RESTORE, blob, -1, size, expected);
            CLOSE(blob);
        }
        if (r == VAULT_OK) {
            r = write_event(v, fd, 'S', id, live_origin(p), "");
        }
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_list(Vault *v, const Principal *p, uint32_t cursor,
                       VaultEntry out[VAULT_PAGE_ENTRIES], size_t *count, uint32_t *next) {
    return vault_search(v, p, cursor, "", NULL, out, count, next);
}

/** Return a row in caller-owned memory, never a borrowed index entry. */
static VaultCategory *visible_category(Vault *v, const Principal *p, uint32_t id,
                                       VaultCategory *rows, size_t count) {
    const VaultEntry *entry = visible_entry(v, p, id);
    return entry ? vault_category_match(rows, count, entry->category) : NULL;
}

/** Count each visible file at most once under the index lock. Only the window
 * supplies new names. Earlier files suppress duplicates, later ones affect
 * totals but never the continuation ID.
 */
static size_t category_page(Vault *v, const Principal *p, uint32_t start,
                            VaultCategory out[VAULT_PAGE_ENTRIES], uint32_t *next) {
    VaultCategoryWindow window = {0};
    VaultFileRange page = page_file_range(v, start);
    uint32_t id;
    while (next_file_id(v, &page, &id)) {
        const VaultEntry *entry = visible_entry(v, p, id);
        if (entry) {
            vault_category_collect(&window, entry);
        }
    }
    size_t remaining = window.used;
    VaultFileRange earlier = file_range(v, 1, start);
    while (remaining && next_file_id(v, &earlier, &id)) {
        VaultCategory *row = visible_category(v, p, id, window.rows, window.used);
        if (row && row->count) {
            row->count = 0;
            remaining--;
        }
    }
    uint32_t resume = page.end;
    size_t count = vault_category_select(&window, out, &resume);
    *next = resume <= v->last ? resume : 0;
    VaultFileRange later = file_range(v, page.end, v->last + 1);
    while (count && next_file_id(v, &later, &id)) {
        VaultCategory *row = visible_category(v, p, id, out, count);
        if (row) {
            row->count++;
        }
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
        out[(*count)++] = (*vault_event(v, index));
    }
    *next = index < v->event_count ? index + 1 : 0;
    CLOSE(fd);
    return VAULT_OK;
}

/* The caller resolved the destination under this lock. Identical names
 * denote the same board. Without a catalog, only global management exists.
 * Hiding a file has no destination, so only its source needs a check. */
static int manages_file_boards(const Vault *v, const Principal *p, const char *source,
                               const FileDestination *dest) {
    if (!dest->name || !v->catalog.board_count) {
        return board_manage(v, p, source);
    }
    if (strcmp(source, dest->name) && !board_manage(v, p, source)) {
        return 0;
    }
    return dest->index >= 0 && board_manage_at(v, p, dest->index);
}

static VaultResult change(Vault *v, const Principal *p, uint32_t id, const char *category) {
    if (!allowed_or_manager(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!valid_file_id(id) || (category && !vault_category_valid(category))) {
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
    } else if (!manages_file_boards(v, p, file->entry.category, &locked.target)) {
        r = VAULT_DENIED;
    } else if (category ? strcmp(category, file->entry.category) != 0 : !file->hidden) {
        r = write_event(v, locked.index_fd, category ? 'C' : 'H', id, live_origin(p),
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
    VaultResult r = begin_file(v, id, allowed(p, CAP_VAULT_READ), &reader->index_fd);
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
        reader->blob_fd = open_payload(v, id, &reader->file->entry.size);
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

/* Borrow the descriptor and leave it just past the compared bytes. Seek
 * even for a zero-length overlap so a resumed write starts at the right
 * offset. Only a complete read reports a count. */
static VaultResult read_payload_range(int fd, uint32_t size, uint32_t offset, unsigned char *out,
                                      size_t limit, size_t *count) {
    if (offset > size) {
        return VAULT_INVALID;
    }
    size_t n = size - offset;
    if (n > limit) {
        n = limit;
    }
    if (SEEK(fd, offset, SEEK_SET) < 0 || !io_all(fd, out, n, 0)) {
        return VAULT_STORAGE;
    }
    *count = n;
    return VAULT_OK;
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
    r = read_payload_range(reader.blob_fd, reader.file->entry.size, offset, out, limit, count);
    close_reader(&reader);
    return r;
}

VaultResult vault_hide(Vault *v, const Principal *p, uint32_t id) {
    return change(v, p, id, NULL);
}

typedef enum { PAYLOAD_ERROR = -1, PAYLOAD_ABSENT = 0, PAYLOAD_PRESENT = 1 } PayloadStatus;

/** A zero-length file is present. Only ENOENT permits trying another name.
 * Leave size untouched unless measurement succeeds. */
static PayloadStatus file_size(const char *name, uint64_t *size) {
    int fd = regular_open(name, O_RDONLY);
    if (fd < 0) {
        return errno == ENOENT ? PAYLOAD_ABSENT : PAYLOAD_ERROR;
    }
    VaultResult result = measure_payload(fd, size);
    CLOSE(fd);
    return result == VAULT_OK ? PAYLOAD_PRESENT : PAYLOAD_ERROR;
}

/** Keep the resolved name for callers that will open the selected payload. */
static PayloadStatus payload_size(const Vault *v, uint32_t id, VaultPayloadKind kind,
                                  char file[VAULT_PATH_CAPACITY], uint64_t *size) {
    if (!vault_payload_path(v->root, id, kind, file)) {
        return PAYLOAD_ERROR;
    }
    return file_size(file, size);
}

/* The directory scan already includes every numbered file, even orphaned
 * parts. Only add the unreceived portion of each live reservation. */
static VaultResult count_reserved_bytes(Vault *v, VaultUsage *usage) {
    char file[VAULT_PATH_CAPACITY];
    for (unsigned i = 0; i < v->active.count; i++) {
        uint32_t id = v->active.ids[i];
        uint32_t reserved = vault_file(v, id)->upload.size;
        uint64_t bin = 0;
        uint64_t part = 0;
        PayloadStatus stored = payload_size(v, id, VAULT_BIN, file, &bin);
        PayloadStatus partial = payload_size(v, id, VAULT_PART, file, &part);
        if (stored == PAYLOAD_ERROR || partial == PAYLOAD_ERROR ||
            !vault_usage_reservation(usage, reserved, bin, part)) {
            return VAULT_STORAGE;
        }
    }
    return VAULT_OK;
}

/* Include unindexed files and count both suffixes when they coexist.
 * Resolve the size exactly as for live reservations. Close the directory
 * before consulting the reservation list or returning an error. */
static VaultResult count_stored_bytes(const Vault *v, VaultUsage *usage) {
    DIR *dir = opendir(v->root);
    if (!dir) {
        return VAULT_STORAGE;
    }
    struct dirent *de;
    VaultResult result = VAULT_OK;
    while ((de = readdir(dir)) != NULL) {
        uint32_t number;
        VaultPayloadKind kind;
        if (!vault_parse_payload(de->d_name, &number, &kind)) {
            continue;
        }
        uint64_t bytes = 0;
        char file[VAULT_PATH_CAPACITY];
        if (!valid_file_id(number) ||
            payload_size(v, number, kind, file, &bytes) != PAYLOAD_PRESENT ||
            !vault_usage_payload(usage, number, bytes)) {
            result = VAULT_STORAGE;
            break;
        }
    }
    closedir(dir);
    return result;
}

/** Under the index lock, check journal space before examining payloads.
 * The caller has checked destination access and operation-specific limits.
 * Assign an ID only after counting stored and reserved bytes.
 */
static VaultResult allocate_file_id(Vault *v, size_t events, uint32_t size, uint32_t *id) {
    if (!event_room(v, events)) {
        return VAULT_LIMIT;
    }
    VaultUsage usage = {.highest = v->last};
    VaultResult result = count_stored_bytes(v, &usage);
    if (result == VAULT_OK) {
        result = count_reserved_bytes(v, &usage);
    }
    if (result != VAULT_OK) {
        return result;
    }
    return vault_quota_next(&v->quota, &usage, size, id) ? VAULT_OK : VAULT_LIMIT;
}

/* Under the index lock a fresh import needs one slot, a reservation also
 * needs its eventual outcome. Copies keep the original creation time. */
static VaultResult allocate_new_entry(Vault *v, VaultEntry *entry, VaultEntryKind kind) {
    if (kind == VAULT_RESERVATION && !reservation_available(v, entry->publisher, NEW_RESERVATION)) {
        return VAULT_LIMIT;
    }
    size_t events = kind == VAULT_RESERVATION ? VAULT_UPLOAD_EVENTS : IMPORT_EVENTS;
    VaultResult result = allocate_file_id(v, events, entry->size, &entry->id);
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

/* Unlink only internally numbered, regular unpublished files under the lock. */
static int remove_staged(const char *file) {
    uint64_t size;
    PayloadStatus status = file_size(file, &size);
    return status == PAYLOAD_ABSENT || (status == PAYLOAD_PRESENT && !remove(file));
}

/* Finish a group of removals under the index lock. Sync even if a retry
 * finds the last name already gone. Earlier failures must short-circuit. */
static VaultResult remove_and_sync(Vault *v, const char *file) {
    if (!remove_staged(file) || !dir_sync(v)) {
        return VAULT_STORAGE;
    }
    return VAULT_OK;
}

typedef enum { REMOVE_DELETED_FILE, REMOVE_ACTIVE_UPLOAD } PayloadRemoval;

static VaultResult remove_numbered_payload(Vault *v, uint32_t id, PayloadRemoval removal) {
    char file[VAULT_PATH_CAPACITY];
    if (removal == REMOVE_ACTIVE_UPLOAD) {
        if (!vault_payload_path(v->root, id, VAULT_PART, file) || !remove_staged(file)) {
            return VAULT_STORAGE;
        }
    }
    if (!vault_payload_path(v->root, id, VAULT_BIN, file)) {
        return VAULT_STORAGE;
    }
    return remove_and_sync(v, file);
}

/* Consume the exclusive target descriptor, borrowing the source. Only a
 * successful import supplies a new digest. A copy must match the original. */
static int write_new_payload(Vault *v, PayloadOperation operation, int source, int target,
                             VaultEntry *entry) {
    unsigned char sum[32];
    int ok;
    if (operation == PAYLOAD_COPY) {
        ok = check_payload(v, operation, source, target, entry->size, entry->sha256) == VAULT_OK;
    } else {
        ok = payload_digest(v, operation, source, target, entry->size, sum);
    }
    if (ok) {
        ok = !SYNC(target);
    }
    CLOSE(target);
    if (!ok || !dir_sync(v)) {
        return 0;
    }
    if (operation == PAYLOAD_IMPORT) {
        memcpy(entry->sha256, sum, sizeof(sum));
    }
    return 1;
}

/** Import and copy own their exclusive target until the index write.
 * Borrow both descriptors under the index lock. Only import fills the digest.
 * Discard the target only when we know no index record could reference it.
 */
static VaultResult publish_payload(Vault *v, PayloadOperation operation, int source, int index_fd,
                                   VaultEntry *entry) {
    if (operation != PAYLOAD_IMPORT && operation != PAYLOAD_COPY) {
        return VAULT_INVALID;
    }
    char dest[VAULT_PATH_CAPACITY];
    if (!vault_payload_path(v->root, entry->id, VAULT_BIN, dest)) {
        return VAULT_STORAGE;
    }
    int target = regular_open(dest, O_WRONLY | O_CREAT | O_EXCL);
    if (target < 0) {
        return VAULT_STORAGE;
    }
    VaultResult result = VAULT_STORAGE;
    if (write_new_payload(v, operation, source, target, entry)) {
        result = append(v, index_fd, entry, VAULT_PUBLICATION);
        /* Denial and capacity errors precede the first write. A storage error
         * may mean the record was written but could not be synced. */
        if (result != VAULT_DENIED && result != VAULT_LIMIT) {
            return result;
        }
    }
    VaultResult cleanup = remove_and_sync(v, dest);
    return cleanup == VAULT_OK ? result : cleanup;
}

/* Borrow the source. Check its size before locking the index and resolving
 * the destination. An unreadable size historically reports VAULT_LIMIT. */
static VaultResult import_open_file(Vault *v, const Principal *p, int source_fd, VaultEntry *entry,
                                    VaultEntry *out) {
    uint64_t size;
    if (measure_payload(source_fd, &size) != VAULT_OK || size > ln_file_byte_limit()) {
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
    if (!allowed(p, CAP_VAULT_MANAGE)) {
        return VAULT_DENIED;
    }
    VaultEntry entry = {0};
    if (!vault_board_path_valid(category) ||
        !prepare_entry(&entry, p, name, description, category)) {
        return VAULT_INVALID;
    }
    int source_fd = regular_open(source, O_RDONLY);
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
    if (!allowed(p, CAP_VAULT_UPLOAD))
        return VAULT_DENIED;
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
    result = append(v, index_fd, &entry, VAULT_RESERVATION);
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
    if (!valid_file_id(id)) {
        return VAULT_INVALID;
    }
    const VaultFileState *file = file_slot(v, id);
    if (!file || !file->state) {
        return VAULT_NOT_FOUND;
    }
    if (scope != UPLOAD_OWNER_OR_MANAGER || !allowed(p, CAP_VAULT_MANAGE)) {
        int committed = file->state == VAULT_UPLOAD_COMMITTED;
        if (committed && file->hidden) {
            return VAULT_NOT_FOUND;
        }
        const char *category = committed ? file->entry.category : file->upload.category;
        if (!allowed(p, CAP_VAULT_UPLOAD) || strcmp(file->upload.publisher, p->subject) ||
            !existing_file_access(v, p, category, CHECK_UPLOAD)) {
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
    VaultResult result = begin(v, &fd);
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

typedef struct {
    char name[VAULT_PATH_CAPACITY];
    uint64_t size;
    int staged;
} UploadSource;

/* Under the index lock, prefer the numbered payload even if the partial
 * file still exists. Only absence permits falling back to the partial file. */
static int locate_upload(Vault *v, uint32_t id, UploadSource *source) {
    source->size = 0;
    PayloadStatus status = payload_size(v, id, VAULT_BIN, source->name, &source->size);
    if (status == PAYLOAD_ERROR) {
        return 0;
    }
    source->staged = status == PAYLOAD_PRESENT;
    return source->staged || vault_payload_path(v->root, id, VAULT_PART, source->name);
}

typedef enum { UPLOAD_RESUME, UPLOAD_FINALIZE } UploadIntent;

/* Resolve and open under the index lock. Resume may create a missing part,
 * finalization may do so only for an empty reservation. Never recreate a
 * staged payload or open it for resume. Only success transfers the descriptor. */
static VaultResult open_upload_source(Vault *v, uint32_t id, uint32_t reserved, UploadIntent intent,
                                      UploadSource *source, int *fd) {
    if (!locate_upload(v, id, source)) {
        return VAULT_STORAGE;
    }
    if (source->staged && intent == UPLOAD_RESUME) {
        return VAULT_INVALID;
    }
    int create_part = !source->staged && (intent == UPLOAD_RESUME || !reserved);
    int blob = regular_open(source->name, O_RDWR);
    if (blob < 0 && errno == ENOENT && create_part) {
        blob = regular_open(source->name, O_RDWR | O_CREAT | O_EXCL);
    }
    if (blob < 0) {
        return VAULT_STORAGE;
    }
    *fd = blob;
    return VAULT_OK;
}

/* Status and resume must agree on the next offset. Check the full on-disk
 * length before narrowing it to the reservation's 32-bit byte count. */
static VaultResult upload_progress(uint64_t size, uint32_t reserved, uint32_t *offset) {
    if (size > reserved) {
        return VAULT_STORAGE;
    }
    *offset = (uint32_t)size;
    return VAULT_OK;
}

static VaultResult received(Vault *v, uint32_t id, uint32_t reserved, uint32_t *size) {
    UploadSource source;
    if (!locate_upload(v, id, &source)) {
        return VAULT_STORAGE;
    }
    if (!source.staged && file_size(source.name, &source.size) == PAYLOAD_ERROR) {
        return VAULT_STORAGE;
    }
    return upload_progress(source.size, reserved, size);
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
        result = received(v, id, out->size, &out->received);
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

typedef struct {
    int fd;
    uint32_t size;
} UploadPart;

/* Once staged for publication, a payload may only be verified again or
 * cancelled. Only success transfers an open descriptor to the caller. */
static VaultResult open_upload_part(Vault *v, uint32_t id, uint32_t reserved, UploadPart *part) {
    UploadSource source;
    int blob;
    VaultResult result = open_upload_source(v, id, reserved, UPLOAD_RESUME, &source, &blob);
    if (result != VAULT_OK) {
        return result;
    }
    uint64_t size;
    if (measure_payload(blob, &size) != VAULT_OK ||
        upload_progress(size, reserved, &part->size) != VAULT_OK) {
        CLOSE(blob);
        return VAULT_STORAGE;
    }
    part->fd = blob;
    return VAULT_OK;
}

/* The requested range fits the reservation. Compare overlap in place before
 * rechecking the guard, even on a complete retry with no new bytes to write. */
static VaultResult write_upload_suffix(Vault *v, UploadPart part, uint32_t offset,
                                       const unsigned char *bytes, size_t count, uint32_t *out) {
    unsigned char previous[VAULT_BLOCK];
    size_t prefix;
    VaultResult result = read_payload_range(part.fd, part.size, offset, previous, count, &prefix);
    if (result != VAULT_OK) {
        return result;
    }
    if (memcmp(previous, bytes, prefix)) {
        return VAULT_INVALID;
    }
    if (!authorized(v)) {
        return VAULT_DENIED;
    }
    if (!io_all(part.fd, (unsigned char *)bytes + prefix, count - prefix, 1) || SYNC(part.fd) ||
        !dir_sync(v)) {
        return VAULT_STORAGE;
    }
    uint32_t end = offset + (uint32_t)count;
    *out = end > part.size ? end : part.size;
    return VAULT_OK;
}

VaultResult vault_upload_write_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                                     const unsigned char *bytes, size_t count, uint32_t *out) {
    *out = 0;
    if (!allowed(p, CAP_VAULT_UPLOAD)) {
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
        UploadPart part;
        result = open_upload_part(v, id, reserved, &part);
        if (result == VAULT_OK) {
            result = write_upload_suffix(v, part, offset, bytes, count, out);
            CLOSE(part.fd);
        }
    }
    CLOSE(locked.index_fd);
    return result;
}

typedef enum { CHANGE_DESCRIPTION, CHANGE_ASCII, RECLAIM_FILE } PublisherChange;

/* Check management once before considering the publisher exception. A
 * missing category in a configured catalog has no publisher fallback.
 * Reclaim checks read capability here because its outer gate checks upload. */
static int manager_or_publisher(const Vault *v, const Principal *p, const VaultEntry *entry,
                                PublisherChange change) {
    int index = vault_catalog_index(&v->catalog, entry->category);
    if (manages_category(v, p, entry->category, index)) {
        return 1;
    }
    if (change == RECLAIM_FILE && !allowed(p, CAP_VAULT_READ)) {
        return 0;
    }
    if (strcmp(entry->publisher, p->subject)) {
        return 0;
    }
    if (index < 0) {
        return !v->catalog.board_count;
    }
    /* Only ASCII checks the upload ACL before the read path. */
    unsigned board = (unsigned)index;
    if (change == CHANGE_ASCII) {
        return board_upload_at(v, p, board, BOARD_NOT_MANAGER);
    }
    return board_path_readable(v, p, board) && board_upload_at(v, p, board, BOARD_READER);
}

/* Record deletion first. Recheck permissions even when retrying just the
 * cleanup. The borrowed file must not be used after writing the event. */
static VaultResult reclaim_locked(Vault *v, int fd, const Principal *p, uint32_t id) {
    const VaultFileState *file = indexed_file(v, id);
    if (!file) {
        return VAULT_NOT_FOUND;
    }
    const VaultEntry *entry = &file->entry;
    if (!manager_or_publisher(v, p, entry, RECLAIM_FILE)) {
        return VAULT_DENIED;
    }
    if (!file->deleted) {
        VaultResult result = write_event(v, fd, 'F', id, live_origin(p), "");
        if (result != VAULT_OK) {
            return result;
        }
    }
    return remove_numbered_payload(v, id, REMOVE_DELETED_FILE);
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
    VaultResult result = remove_numbered_payload(v, id, REMOVE_ACTIVE_UPLOAD);
    if (result != VAULT_OK) {
        return result;
    }
    return write_event(v, fd, 'X', id, live_origin(p), "");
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

/** Verify an already open payload against the reservation. The descriptor
 * and metadata remain owned by the caller. A mismatch is distinct from I/O failure.
 */
static VaultResult verify_upload(Vault *v, int blob, const VaultEntry *upload) {
    VaultResult r = check_payload_length(blob, upload->size);
    if (r != VAULT_OK) {
        return r;
    }
    r = check_payload(v, PAYLOAD_UPLOAD, blob, -1, upload->size, upload->sha256);
    if (r != VAULT_OK) {
        return r;
    }
    return SYNC(blob) ? VAULT_STORAGE : VAULT_OK;
}

static int link_upload(Vault *v, uint32_t id, const char *part) {
    char file[VAULT_PATH_CAPACITY];
    if (!vault_payload_path(v->root, id, VAULT_BIN, file)) {
        return 0;
    }
#ifdef _WIN32
    return CreateHardLinkA(file, part, NULL) != 0;
#else
    return link(part, file) == 0;
#endif
}

/** Under the index lock, stage verified data without publishing it in the index.
 * A retry may find the numbered file already linked. Verify it again and never
 * replace it. Keep the two directory syncs on either side of part removal.
 */
static VaultResult stage_upload(Vault *v, uint32_t id, const VaultEntry *upload) {
    UploadSource source;
    int blob;
    VaultResult r = open_upload_source(v, id, upload->size, UPLOAD_FINALIZE, &source, &blob);
    if (r != VAULT_OK) {
        return r;
    }
    r = verify_upload(v, blob, upload);
    CLOSE(blob);
    if (r != VAULT_OK) {
        return r;
    }
    if (!source.staged && !link_upload(v, id, source.name)) {
        return VAULT_STORAGE;
    }
    if (!dir_sync(v)) {
        return VAULT_STORAGE;
    }
    /* Cleanup always targets the partial name, never the staged payload. */
    if (source.staged && !vault_payload_path(v->root, id, VAULT_PART, source.name)) {
        return VAULT_STORAGE;
    }
    return remove_and_sync(v, source.name);
}

VaultResult vault_upload_finish(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    if (!allowed(p, CAP_VAULT_UPLOAD)) {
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
        result = stage_upload(v, id, &upload);
        if (result == VAULT_OK) {
            result = write_event(v, locked.index_fd, 'P', id, live_origin(p), "");
        }
    } else if (locked.reservation->state != VAULT_UPLOAD_COMMITTED) {
        result = VAULT_INVALID;
    }
    if (result == VAULT_OK) {
        *out = vault_file(v, id)->entry;
    }
    CLOSE(locked.index_fd);
    return result;
}

/* File ownership never authorizes a rename or ownership transfer. The
 * description checks both board permissions; the ASCII flag checks upload.
 */
static int can_edit_property(Vault *v, const Principal *p, const VaultEntry *entry,
                             VaultProperty kind) {
    if (kind == VAULT_EDIT_DESCRIPTION) {
        return manager_or_publisher(v, p, entry, CHANGE_DESCRIPTION);
    }
    if (kind == VAULT_EDIT_ASCII) {
        return manager_or_publisher(v, p, entry, CHANGE_ASCII);
    }
    return board_manage(v, p, entry->category);
}

static VaultResult file_property(Vault *v, const Principal *p, uint32_t id, VaultProperty kind,
                                 const char *value) {
    if (kind == VAULT_EDIT_DESCRIPTION) {
        if (!allowed_or_manager(p, CAP_VAULT_UPLOAD | CAP_VAULT_READ)) {
            return VAULT_DENIED;
        }
    } else if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!valid_file_id(id) || !vault_property_valid(kind, value)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    /* Hidden entries remain editable. Only an unchanged description skips
     * the event, and only after the caller has passed the same checks.
     */
    const VaultFileState *file = retained_file(v, id);
    if (!file) {
        result = VAULT_NOT_FOUND;
    } else if (!can_edit_property(v, p, &file->entry, kind)) {
        result = VAULT_DENIED;
    } else if (kind != VAULT_EDIT_DESCRIPTION || strcmp(file->entry.description, value)) {
        result = write_event(v, fd, (char)kind, id, live_origin(p), value);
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
        const VaultFileState *file = vault_file(v, id);
        if (!file->deleted &&
            ((file->entry.id && !strcmp(file->entry.category, name)) ||
             (file->state == VAULT_UPLOAD_ACTIVE && !strcmp(file->upload.category, name)))) {
            return 1;
        }
    }
    return 0;
}

/** Write the length, fragments and commit in order under one lock and timestamp.
 * The caller handles a failed partial write. No further events may follow it.
 */
static VaultResult write_guide(Vault *v, int fd, uint32_t id, EventOrigin origin, const char *value,
                               VaultGuideFormat format) {
    size_t length = strlen(value);
    char text[VAULT_GUIDE_LIVE_BYTES + 1];
    snprintf(text, sizeof(text), "%zu", length);
    VaultResult r = write_event(v, fd, 'i', id, origin, text);
    for (size_t pos = 0; r == VAULT_OK && pos < length;) {
        size_t size = vault_guide_fragment(value + pos, length - pos, format);
        if (!size) {
            return VAULT_STORAGE;
        }
        memcpy(text, value + pos, size);
        text[size] = 0;
        r = write_event(v, fd, 'j', id, origin, text);
        pos += size;
    }
    return r == VAULT_OK ? write_event(v, fd, 'k', id, origin, "") : r;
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
    if (!board_manage_at(v, p, scope)) {
        return VAULT_DENIED;
    }
    uint32_t id = (uint32_t)index + 1;
    if (kind == 'o' && !allowed(p, CAP_VAULT_MANAGE)) {
        return write_event(v, fd, kind, id, live_origin(p), value);
    }
    if (menu && vault_board_has_files(v, name)) {
        return VAULT_INVALID;
    }
    if (!event_room(v, vault_metadata_slots(kind, value))) {
        return VAULT_LIMIT;
    }
    if (kind != 'i') {
        return write_event(v, fd, kind, id, live_origin(p), value);
    }
    VaultResult r = write_guide(v, fd, id, live_origin(p), value, VAULT_GUIDE_LIVE);
    if (r != VAULT_OK) {
        v->broken = 1;
    }
    return r;
}

VaultResult vault_board_metadata(Vault *v, const Principal *p, const char *name, char kind,
                                 const char *value) {
    if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    /* Other metadata events leave the layout untouched and never request MENU. */
    VaultBoardLayout layout = {0};
    if (!vault_board_path_valid(name) || !vault_board_metadata_valid(kind, value, &layout)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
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
        VaultResult r =
            write_event(copy, out, fields[i].action, id, snapshot_origin, fields[i].value);
        if (r != VAULT_OK) {
            return r;
        }
    }
    return VAULT_OK;
}

/** Emit a board before any child so replay can resolve its parent. */
static VaultResult snapshot_board(Vault *copy, int out, uint32_t id,
                                  const VaultCatalogBoard *board) {
    char text[241];
    const VaultPolicy *policy = &board->policy;
    vault_policy_format(text, policy->name, policy->read, policy->upload);
    VaultResult r = write_event(copy, out, 'B', 0, snapshot_origin, text);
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
    r = write_event(copy, out, 'v', id, snapshot_origin, text);
    if (r == VAULT_OK && *board->info) {
        return write_guide(copy, out, id, snapshot_origin, board->info, VAULT_GUIDE_SNAPSHOT);
    }
    return r;
}

/** Append the initial record from a separate, locked source index. Direct
 * publications and unfinished reservations already have the required fields.
 * Only a committed upload combines current metadata with the reservation's
 * original publisher and time. Replay applies the commit and owner change later. */
static VaultResult snapshot_registration(Vault *copy, int out, const VaultFileState *file) {
    if (!file->upload.id) {
        return append(copy, out, &file->entry, VAULT_PUBLICATION);
    }
    if (file->state != VAULT_UPLOAD_COMMITTED) {
        return append(copy, out, &file->upload, VAULT_RESERVATION);
    }
    VaultEntry reservation = file->entry;
    strcpy(reservation.publisher, file->upload.publisher);
    reservation.created = file->upload.created;
    return append(copy, out, &reservation, VAULT_RESERVATION);
}

/* Persist the last protocol before replaying the upload outcome. Active
 * reservations have no outcome yet and retain their reserved journal slot. */
static VaultResult snapshot_transfer(Vault *copy, int out, uint32_t id,
                                     const VaultFileState *file) {
    if (*file->protocol) {
        VaultResult result = write_event(copy, out, 'Q', id, snapshot_origin, file->protocol);
        if (result != VAULT_OK) {
            return result;
        }
    }
    if (file->state == VAULT_UPLOAD_COMMITTED) {
        EventOrigin commit = {.actor = file->upload.publisher, .at = file->entry.created};
        return write_event(copy, out, 'P', id, commit, "");
    }
    if (file->state == VAULT_UPLOAD_CANCELLED) {
        EventOrigin cancel = {.actor = file->upload.publisher, .at = 0};
        return write_event(copy, out, 'X', id, cancel, "");
    }
    return VAULT_OK;
}

/* Only the destination index may be updated while file is borrowed. */
static VaultResult snapshot_file(Vault *copy, int out, uint32_t id, const VaultFileState *file) {
    if (!file->entry.id && !file->upload.id) {
        return VAULT_OK;
    }
    VaultResult r = snapshot_registration(copy, out, file);
    if (r == VAULT_OK) {
        r = snapshot_transfer(copy, out, id, file);
    }
    if (r != VAULT_OK || !file->entry.id) {
        return r;
    }
    const SnapshotField fields[] = {
        {'O', file->entry.publisher,
         file->upload.id && strcmp(file->upload.publisher, file->entry.publisher)},
        {'T', "1", file->entry.ascii},
        {file->deleted ? 'F' : 'H', "", file->deleted || file->hidden},
    };
    return snapshot_fields(copy, out, id, fields, sizeof(fields) / sizeof(fields[0]));
}

/* Replay into an independent index. Verify the high-water mark and the
 * ordered list of pending uploads before the final sync. Both handles and
 * the output descriptor remain owned by the caller. */
static VaultResult write_snapshot(Vault *source, Vault *copy, int out) {
    copy->quota = (VaultQuota){VAULT_ID_MAX, VAULT_ID_MAX, UINT64_MAX};
    if (!write_index_header(out)) {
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
        VaultResult r = snapshot_file(copy, out, id, vault_file(source, id));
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
    VaultResult r = begin(v, &input);
    if (r != VAULT_OK) {
        return r;
    }
    int out = regular_open(output, O_RDWR | O_CREAT | O_EXCL);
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
    if (!allowed(p, CAP_VAULT_READ) || strlen(password) > BOARD_PASSWORD_MAX_BYTES) {
        return VAULT_DENIED;
    }
    int fd;
    VaultResult result = begin(v, &fd);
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
    VaultResult r = begin(v, &fd);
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
    FileDestination dest;
    if (!resolve_destination(v, category, &dest) ||
        !manages_file_boards(v, p, copy->category, &dest)) {
        return VAULT_DENIED;
    }
    /* Management is proven for this destination, but a menu still rejects copies. */
    if (!accepts_upload(v, p, &dest, BOARD_MANAGER)) {
        return VAULT_DENIED;
    }
    if (copy->size > ln_file_byte_limit()) {
        return VAULT_LIMIT;
    }
    return allocate_file_id(v, COPY_EVENTS, copy->size, &copy->id);
}

/* The publication keeps the source publisher. Each subsequent event records
 * the copying operator at the time of that write and has its own guard. */
static VaultResult record_copy_metadata(Vault *v, int fd, const Principal *p,
                                        const VaultEntry *copy) {
    VaultResult result = write_event(v, fd, 'Q', copy->id, live_origin(p), "COPY");
    if (result != VAULT_OK || !copy->ascii) {
        return result;
    }
    return write_event(v, fd, 'T', copy->id, live_origin(p), "1");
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
    int source = open_payload(v, original, NULL);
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
    VaultResult result = begin(v, &fd);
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
    if (!event_room(v, 1)) {
        return VAULT_LIMIT;
    }
    return write_event(v, fd, 'Q', id, live_origin(p), protocol);
}

VaultResult vault_upload_protocol(Vault *v, const Principal *p, uint32_t id, const char *protocol) {
    if (!vault_protocol_fits(protocol) || !vault_category_valid(protocol)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = begin(v, &fd);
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
