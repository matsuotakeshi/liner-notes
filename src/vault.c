#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault_record.h"
#include "vault_policy.h"
#include "runtime_limits.h"
#include "vault.h"
#include "vault_filter.h"
#include "decimal_input.h"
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
#define FILE_BOARDS 1024
typedef struct {
    VaultPolicy policy;
    int parent; /* Earlier catalog index, rebuilt on replay. Only the root has no parent. */
    char display[VAULT_BOARD_DISPLAY_BYTES + 1];
    char info[VAULT_GUIDE_BYTES + 1];
    char sigop[VAULT_BOARD_SIGOP_BYTES + 1];
    char password[VAULT_BOARD_PASSWORD_BYTES + 1];
    uint32_t revision;
    VaultBoardLayout layout;
} FileBoard;
_Static_assert(sizeof(((VaultBoard *)0)->display) == VAULT_BOARD_DISPLAY_BYTES + 1,
               "board display size");
_Static_assert(sizeof(((VaultBoard *)0)->sigop) == VAULT_BOARD_SIGOP_BYTES + 1, "board SIGOP size");
_Static_assert(sizeof(((VaultBoard *)0)->info) == VAULT_GUIDE_BYTES + 1, "board guide size");
typedef struct {
    VaultEntry entry, upload;
    unsigned char state, hidden, deleted;
    char protocol[VAULT_PROTOCOL_BYTES + 1];
} FileState;
struct Vault {
    char root[3500];
    uint32_t last;
    FileBoard boards[FILE_BOARDS];
    unsigned board_count;
    /* Sorted by exact name, independent of display order and password grant IDs. */
    unsigned boards_by_name[FILE_BOARDS];
    /* Derived under the index lock. Never store visibility or upload decisions here. */
    unsigned sorted_boards[FILE_BOARDS];
    int board_order_valid;
    VaultGuideReader guide;
    int (*guard)(void *);
    void *guard_context;
    int64_t loaded;
    int broken;
    uint32_t event_count;
    DbIndex events_db;
    DbIndex files_db;
    /* Rebuilt in increasing ID order by replay. Keep IDs, never cache pointers. */
    uint32_t active_ids[VAULT_UPLOADS];
    unsigned active_uploads;
    VaultQuota quota;
};
static FileState *vault_file(Vault *v, uint32_t id) {
    if (!v->files_db.sql)
        db_open(&v->files_db, NULL, "", sizeof(FileState));
    return db_at(&v->files_db, id);
}
static VaultEvent *vault_event(Vault *v, uint32_t id) {
    if (!v->events_db.sql)
        db_open(&v->events_db, NULL, "", sizeof(VaultEvent));
    return db_at(&v->events_db, id);
}
void vault_hex(const unsigned char hash[32], char text[65]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        text[i * 2] = hex[hash[i] >> 4];
        text[i * 2 + 1] = hex[hash[i] & 15];
    }
    text[64] = 0;
}
const char *vault_result_name(VaultResult r) {
    static const char *names[] = {"OK",   "DENIED",  "NOT_FOUND", "INVALID",
                                  "BUSY", "STORAGE", "LIMIT"};
    return r <= VAULT_LIMIT ? names[r] : "STORAGE";
}
static int path(Vault *v, char out[4096], uint32_t id) {
    int n = id ? snprintf(out, 4096, "%s/%08u.bin", v->root, id)
               : snprintf(out, 4096, "%s/index.dat", v->root);
    return n > 0 && n < 4096;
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
    int fd = plen >= 9 && !strcmp(p + plen - 9, "index.dat")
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

/* Open only an authorized numbered payload. The caller owns the descriptor.
 * Reads and restores check the indexed length immediately. Copies must instead
 * detect a length mismatch during their guarded stream into the new file. */
static int open_payload(Vault *v, uint32_t id, const uint32_t *expected_size) {
    char name[4096];
    if (!id || !path(v, name, id)) {
        return -1;
    }
    int fd = regular_open(name, O_RDONLY);
    if (fd >= 0 && expected_size) {
        struct STAT st;
        if (FSTAT(fd, &st) || st.st_size != *expected_size) {
            CLOSE(fd);
            return -1;
        }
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

/* Return the stable catalog index. Only an insertion needs the position of
 * a missing name in the secondary index. The caller holds the journal lock. */
static int board_lookup(const Vault *v, const char *name, unsigned *insert_at) {
    unsigned first = 0, end = v->board_count;
    while (first < end) {
        unsigned mid = first + (end - first) / 2;
        unsigned index = v->boards_by_name[mid];
        int order = strcmp(v->boards[index].policy.name, name);
        if (!order) {
            return (int)index;
        }
        if (order < 0) {
            first = mid + 1;
        } else {
            end = mid;
        }
    }
    if (insert_at) {
        *insert_at = first;
    }
    return -1;
}

static int board_index(const Vault *v, const char *name) {
    return board_lookup(v, name, NULL);
}

/* Trim one validated component, including the transition to the root "". */
static void board_parent(char *name) {
    char *slash = strrchr(name, '/');
    if (slash) {
        *slash = 0;
    } else {
        *name = 0;
    }
}

typedef struct {
    VaultPolicy policy;
    int index;          /* Negative for insertion. */
    unsigned insert_at; /* Used only for a new name. */
    int parent;
} BoardPolicyTarget;

/* Parents must be registered first. Catalog order is stable across updates
 * and independent of menu order. Never cache an access decision here. */
static int policy_target(const Vault *v, const char *text, BoardPolicyTarget *target) {
    if (!vault_policy_parse(text, &target->policy)) {
        return 0;
    }
    const char *name = target->policy.name;
    target->parent = -1;
    if (*name) {
        char parent[VAULT_CATEGORY_BYTES + 1];
        strcpy(parent, name);
        board_parent(parent);
        target->parent = board_index(v, parent);
        if (target->parent < 0) {
            return 0;
        }
    }
    target->index = board_lookup(v, name, &target->insert_at);
    return target->index >= 0 || v->board_count < FILE_BOARDS;
}

static int board_parent_index(const Vault *v, unsigned index) {
    const FileBoard *board = &v->boards[index];
    if (!*board->policy.name || board->parent < 0 || (unsigned)board->parent >= index) {
        return -1;
    }
    return board->parent;
}

static int is_board_sigop(const FileBoard *board, const Principal *p) {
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
    for (; index >= 0; index = board_parent_index(v, (unsigned)index)) {
        if (is_board_sigop(&v->boards[index], p)) {
            return 1;
        }
    }
    return 0;
}

/* An unregistered file category can be several levels below a delegation.
 * Find the closest catalog ancestor without treating a prefix as a path.
 * This is a scope lookup only. It must never resolve an upload destination. */
static int board_ancestor(const Vault *v, const char *name) {
    char parent[VAULT_CATEGORY_BYTES + 1];
    size_t size = strlen(name);
    if (size >= sizeof(parent)) {
        return -1;
    }
    memcpy(parent, name, size + 1);
    while (*parent) {
        board_parent(parent);
        int index = board_index(v, parent);
        if (index >= 0) {
            return index;
        }
    }
    return -1;
}

static int board_manage(const Vault *v, const Principal *p, const char *name) {
    int index = board_index(v, name);
    if (index < 0 && v->board_count) {
        index = board_ancestor(v, name);
    }
    return board_manage_at(v, p, index);
}

/* Use the catalog index, never the sorted page position, for password grants. */
static int board_allows_at(Vault *v, const Principal *p, unsigned index, int upload) {
    const FileBoard *board = &v->boards[index];
    if (upload && board->layout.menu) {
        return 0;
    }
    if (board_manage_at(v, p, (int)index)) {
        return 1;
    }
    if (upload && !vault_acl_allows(&board->policy.upload_acl, p)) {
        return 0;
    }
    for (;;) {
        if (!vault_acl_allows(&board->policy.read_acl, p) ||
            (board->revision && p->vault_grants[index + 1] != board->revision)) {
            return 0;
        }
        if (!*board->policy.name) {
            return 1;
        }
        int parent = board_parent_index(v, index);
        if (parent < 0) {
            return 0;
        }
        index = (unsigned)parent;
        board = &v->boards[index];
    }
}

/* A manager may inspect a missing name. Upload destinations in a configured
 * catalog must exist even for managers. Unconfigured vaults allow flat names. */
static int board_allows(Vault *v, const Principal *p, const char *name, int upload) {
    if (!v->board_count) {
        return 1;
    }
    int index = board_index(v, name);
    if (index < 0) {
        return board_manage_at(v, p, board_ancestor(v, name));
    }
    return board_allows_at(v, p, (unsigned)index, upload);
}

static int upload_destination(Vault *v, const Principal *p, const char *name) {
    if (!v->board_count) {
        return 1;
    }
    int index = board_index(v, name);
    return index >= 0 && board_allows_at(v, p, (unsigned)index, 1);
}

static uint64_t timestamp(void) {
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now : 0;
}

/** Count before borrowing the destination cell. File lookups can evict previous cells. */
static unsigned active_by_subject(Vault *v, const char *subject) {
    unsigned count = 0;
    for (unsigned i = 0; i < v->active_uploads; i++) {
        const FileState *file = vault_file(v, v->active_ids[i]);
        if (!strcmp(file->upload.publisher, subject)) {
            count++;
        }
    }
    return count;
}

/** Legacy D stores the original entry without its current category. */
static int apply_entry_record(Vault *v, const unsigned char row[VAULT_RECORD_BYTES],
                              VaultEvent *event) {
    VaultEntry entry;
    if (!vault_record_read_entry(row, &entry)) {
        return 0;
    }
    event->file = entry.id;
    if (row[0] == 'D') {
        FileState *file = vault_file(v, entry.id);
        if (!file->entry.id || file->hidden) {
            return 0;
        }
        strcpy(entry.category, file->entry.category);
        if (memcmp(&entry, &file->entry, sizeof(entry))) {
            return 0;
        }
        file->hidden = 1;
        strcpy(event->actor, "unknown");
        return 1;
    }
    if (entry.id <= v->last) {
        return 0;
    }
    if (vault_record_is_reservation(row)) {
        if (v->active_uploads >= VAULT_UPLOADS ||
            v->event_count + v->active_uploads + 2 > VAULT_ID_MAX ||
            active_by_subject(v, entry.publisher) >= VAULT_UPLOADS_PER_SUBJECT) {
            return 0;
        }
        FileState *file = vault_file(v, entry.id);
        file->upload = entry;
        file->state = VAULT_UPLOAD_ACTIVE;
        v->active_ids[v->active_uploads++] = entry.id;
        event->action = 'R';
    } else {
        vault_file(v, entry.id)->entry = entry;
        event->action = 'A';
    }
    v->last = entry.id;
    event->at = entry.created;
    strcpy(event->actor, entry.publisher);
    return 1;
}

static int apply_board_policy(Vault *v, const char *text) {
    BoardPolicyTarget target;
    if (!policy_target(v, text, &target)) {
        return 0;
    }
    if (target.index < 0) {
        unsigned *names = v->boards_by_name;
        unsigned pos = target.insert_at;
        if (pos < v->board_count) {
            memmove(names + pos + 1, names + pos, (v->board_count - pos) * sizeof(*names));
        }
        names[pos] = v->board_count;
        target.index = (int)v->board_count++;
        v->board_order_valid = 0;
    }
    /* B events change rules only. Metadata and password revisions have their own events. */
    FileBoard *board = &v->boards[target.index];
    board->policy = target.policy;
    board->parent = target.parent;
    return 1;
}

static int apply_board_event(Vault *v, const unsigned char row[VAULT_RECORD_BYTES],
                             VaultEvent *event) {
    VaultBoardLayout layout = {0};
    if (!vault_record_read_board_event(row, event, v->board_count, &layout)) {
        return 0;
    }
    FileBoard *board = &v->boards[event->file - 1];
    const char *value = event->after;
    switch (event->action) {
    case 'n':
        strcpy(board->display, value);
        return 1;
    case 'o':
        strcpy(board->sigop, value);
        return 1;
    case 'p':
        strcpy(board->password, value);
        board->revision = *value ? event->sequence : 0;
        return 1;
    case 'v':
        if (board->layout.order != layout.order) {
            v->board_order_valid = 0;
        }
        board->layout = layout;
        return 1;
    case 'i':
    case 'j':
    case 'k':
        return vault_guide_read(&v->guide, event, board->info);
    default:
        return 0;
    }
}

static int apply_upload_event(Vault *v, FileState *file, const VaultEvent *event) {
    if (file->state != VAULT_UPLOAD_ACTIVE || *event->after) {
        return 0;
    }
    unsigned slot = 0;
    while (slot < v->active_uploads && v->active_ids[slot] != event->file) {
        slot++;
    }
    if (slot == v->active_uploads) {
        return 0;
    }
    if (event->action == 'P') {
        if (strcmp(event->actor, file->upload.publisher)) {
            return 0;
        }
        file->entry = file->upload;
        file->entry.created = event->at;
        file->state = VAULT_UPLOAD_COMMITTED;
    } else {
        file->state = VAULT_UPLOAD_CANCELLED;
    }
    v->active_uploads--;
    for (; slot < v->active_uploads; slot++) {
        v->active_ids[slot] = v->active_ids[slot + 1];
    }
    return 1;
}

/** Apply a validated file event after checking the current entry state. */
static int apply_entry_change(FileState *file, VaultEvent *event) {
    VaultEntry *entry = &file->entry;
    const char *value = event->after;
    if (!entry->id || file->deleted) {
        return 0;
    }
    switch (event->action) {
    case 'F':
        if (*value) {
            return 0;
        }
        file->deleted = file->hidden = 1;
        return 1;
    case 'S':
        if (!file->hidden || *value) {
            return 0;
        }
        file->hidden = 0;
        return 1;
    case VAULT_EDIT_OWNER:
        strcpy(event->before, entry->publisher);
        strcpy(entry->publisher, value);
        return 1;
    case VAULT_EDIT_NAME:
        strcpy(event->before, entry->name);
        strcpy(entry->name, value);
        return 1;
    case VAULT_EDIT_ASCII:
        entry->ascii = *value == '1';
        return 1;
    case VAULT_EDIT_DESCRIPTION:
        if (!strcmp(entry->description, value)) {
            return 0;
        }
        strcpy(event->before, entry->description);
        strcpy(entry->description, value);
        return 1;
    case 'H':
        if (file->hidden || *value) {
            return 0;
        }
        file->hidden = 1;
        return 1;
    case 'C':
        if (file->hidden || !strcmp(entry->category, value)) {
            return 0;
        }
        strcpy(event->before, entry->category);
        strcpy(entry->category, value);
        return 1;
    default:
        return 0;
    }
}

/* Journal decoding already validates the category character set. Both live
 * uploads and replay (including COPY records) require a nonempty label. */
static int protocol_fits(const char *label) {
    return *label && strlen(label) <= VAULT_PROTOCOL_BYTES;
}

static int apply_file_event(Vault *v, const unsigned char row[VAULT_RECORD_BYTES],
                            VaultEvent *event) {
    if (!vault_record_read_file_event(row, event, v->last)) {
        return 0;
    }
    const char *value = event->after;
    FileState *file = vault_file(v, event->file);
    if (event->action == 'Q') {
        if ((!file->entry.id && !file->upload.id) || !protocol_fits(value)) {
            return 0;
        }
        strcpy(event->before, file->protocol);
        strcpy(file->protocol, value);
        return 1;
    }
    if (event->action == 'P' || event->action == 'X') {
        return apply_upload_event(v, file, event);
    }
    return apply_entry_change(file, event);
}

/** Both state and audit derive from the same durable record. Reject unknown tags
 * before using them as selectors, including the NUL terminator of a tag list.
 */
static int apply_record(Vault *v, const unsigned char row[VAULT_RECORD_BYTES]) {
    unsigned char tag = row[0];
    if (!tag || v->event_count >= VAULT_ID_MAX || (v->guide.board && tag != 'j' && tag != 'k')) {
        return 0;
    }
    VaultEvent event = {0};
    event.action = (char)tag;
    event.sequence = v->event_count + 1;
    int ok;
    if (strchr("ADRar", tag)) {
        ok = apply_entry_record(v, row, &event);
    } else if (tag == 'B') {
        ok = !vault_record_id(row) && vault_record_read_event(row, &event, 240) &&
             apply_board_policy(v, event.after);
    } else if (strchr("noijkpv", tag)) {
        ok = apply_board_event(v, row, &event);
    } else {
        ok = apply_file_event(v, row, &event);
    }
    if (!ok || v->event_count + 1 + v->active_uploads > VAULT_ID_MAX) {
        return 0;
    }
    *vault_event(v, v->event_count++) = event;
    return 1;
}
/* Reload only committed additions under the same cross-process lock used by
 * local administration. No account-store lock is held inside this library. */
static VaultResult begin(Vault *v, int *out) {
    if (!v || v->broken) {
        return VAULT_STORAGE;
    }
    char p[4096];
    if (!path(v, p, 0)) {
        return VAULT_STORAGE;
    }
    int fd = regular_open(p, O_RDWR);
    if (fd < 0) {
        return VAULT_STORAGE;
    }
#ifdef _WIN32
    OVERLAPPED ov = {0};
    if (!LockFileEx((HANDLE)_get_osfhandle(fd), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                    0, 1, 0, &ov)) {
        CLOSE(fd);
        return VAULT_BUSY;
    }
#else
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (storage_lock(fd, &lock)) {
        CLOSE(fd);
        return VAULT_BUSY;
    }
#endif
    struct STAT st;
    unsigned char header[VAULT_HEADER_BYTES];
    unsigned char row[VAULT_RECORD_BYTES];
    if (FSTAT(fd, &st) || !vault_index_size_valid(st.st_size) || st.st_size < v->loaded ||
        !io_all(fd, header, sizeof(header), 0) ||
        memcmp(header, VAULT_INDEX_MAGIC, sizeof(header))) {
        goto fail;
    }
    if (!v->loaded) {
        v->loaded = VAULT_HEADER_BYTES;
    }
    if (SEEK(fd, v->loaded, SEEK_SET) < 0) {
        goto fail;
    }
    while (v->loaded < st.st_size) {
        if (!io_all(fd, row, VAULT_RECORD_BYTES, 0) || !apply_record(v, row)) {
            goto fail;
        }
        v->loaded += VAULT_RECORD_BYTES;
    }
    if (v->guide.board) {
        goto fail;
    }
    *out = fd;
    return VAULT_OK;
fail:
    v->broken = 1;
    CLOSE(fd);
    return VAULT_STORAGE;
}

static int write_index_header(int fd) {
    unsigned char header[] = VAULT_INDEX_MAGIC;
    return io_all(fd, header, VAULT_HEADER_BYTES, 1);
}

VaultResult vault_init(const char *directory) {
    if (!directory || strlen(directory) >= 3500)
        return VAULT_INVALID;
    if (MKDIR(directory) && errno != EEXIST)
        return VAULT_STORAGE;
    if (!root_ok(directory))
        return VAULT_INVALID;
    Vault *v = NULL;
    char p[4096];
    snprintf(p, sizeof(p), "%s/index.dat", directory);
    int fd = regular_open(p, O_RDWR | O_CREAT | O_EXCL);
    if (fd < 0)
        return vault_open(directory, &v) == VAULT_OK ? (vault_close(v), VAULT_OK) : VAULT_STORAGE;
    int ok = write_index_header(fd) && !SYNC(fd);
    CLOSE(fd);
    if (!ok)
        return VAULT_STORAGE;
    VaultResult r = vault_open(directory, &v);
    if (r == VAULT_OK && !dir_sync(v))
        r = VAULT_STORAGE;
    vault_close(v);
    return r;
}
static int load_limits(Vault *v) {
    v->quota = (VaultQuota){VAULT_MAX_FILES, VAULT_MAX_EVENTS, VAULT_TOTAL_BYTES};
    char path[4096];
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
    while (fgets(line, sizeof(line), f)) {
        if (!strchr(line, '\n') && !feof(f)) {
            ok = 0;
            break;
        }
        line[strcspn(line, "\r\n")] = 0;
        if (*line && *line != '#' && !vault_quota_apply(line, &v->quota, &seen)) {
            ok = 0;
            break;
        }
    }
    if (ferror(f)) {
        ok = 0;
    }
    fclose(f);
    return ok;
}
VaultResult vault_open(const char *directory, Vault **out) {
    *out = NULL;
    struct STAT st;
    if (!directory || strlen(directory) >= 3500 || STAT(directory, &st) || !DIRECTORY(st.st_mode) ||
        !root_ok(directory))
        return VAULT_INVALID;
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

/* A new upload needs its reservation and one terminal record. Copy
 * preflights the entry, its protocol and a possible ASCII flag. */
enum { IMPORT_EVENTS = 1, UPLOAD_EVENTS = 2, COPY_EVENTS = 3 };

/* Under the index lock each active upload already owns one terminal slot.
 * Replayed records obey the format limit, not this configurable write quota. */
static int event_room(const Vault *v, size_t additional) {
    uint64_t used = (uint64_t)v->event_count + v->active_uploads;
    return used <= v->quota.events && additional <= v->quota.events - used;
}

static VaultResult write_record(Vault *v, int fd, unsigned char row[VAULT_RECORD_BYTES]) {
    if (!authorized(v)) {
        return VAULT_DENIED;
    }
    size_t needed = 1;
    if ((row[0] == 'P' || row[0] == 'X') && v->active_uploads) {
        needed = 0;
    } else if (vault_record_is_reservation(row)) {
        needed = UPLOAD_EVENTS;
    }
    if (!event_room(v, needed)) {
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

VaultResult vault_board_check(Vault *v, const Principal *p, const char *category) {
    if (!allowed(p, CAP_VAULT_UPLOAD) || !allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!vault_board_path_valid(category)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (!upload_destination(v, p, category)) {
        r = VAULT_DENIED;
    }
    CLOSE(fd);
    return r;
}
/* The list and the detail view share only these fields. The unnamed board
 * exists before the first board policy is stored. Both callers clear out first. */
static void board_summary(const FileBoard *board, VaultBoard *out) {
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

VaultResult vault_board_get(Vault *v, const Principal *p, const char *name, VaultBoard *out) {
    if (!allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!vault_board_path_valid(name)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    int i = board_index(v, name);
    memset(out, 0, sizeof(*out));
    if (i < 0) {
        if (!v->board_count && !*name) {
            board_summary(NULL, out);
        } else {
            int visible = !v->board_count || board_manage_at(v, p, board_ancestor(v, name));
            r = visible ? VAULT_NOT_FOUND : VAULT_DENIED;
        }
    } else if (!board_allows_at(v, p, (unsigned)i, 0)) {
        r = VAULT_DENIED;
    } else {
        board_summary(&v->boards[i], out);
        strcpy(out->info, v->boards[i].info);
        strcpy(out->sigop, v->boards[i].sigop);
        out->can_manage = board_manage_at(v, p, i);
        out->menu = v->boards[i].layout.menu;
        out->order = v->boards[i].layout.order;
        out->keep = v->boards[i].layout.keep;
        out->locked = v->boards[i].revision != 0;
    }
    CLOSE(fd);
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
    BoardPolicyTarget target;
    if (!board_manage(v, p, name)) {
        r = VAULT_DENIED;
    } else if (!policy_target(v, text, &target)) {
        r = VAULT_INVALID;
    } else if (target.index < 0 || strcmp(v->boards[target.index].policy.read, read) ||
               strcmp(v->boards[target.index].policy.upload, upload)) {
        r = write_event(v, fd, 'B', 0, origin, text);
    }
    CLOSE(fd);
    return r;
}
/* Borrow while locked. Both live changes and replay invalidate the order on
 * additions or priority edits. Start from catalog order to keep ties stable. */
static const unsigned *board_order(Vault *v) {
    unsigned *order = v->sorted_boards;
    if (v->board_order_valid) {
        return order;
    }
    for (unsigned i = 0; i < v->board_count; i++) {
        unsigned j = i;
        while (j && v->boards[order[j - 1]].layout.order > v->boards[i].layout.order) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
    v->board_order_valid = 1;
    return order;
}

/** Discard the previous page before any failure. Check permission before
 * reporting a bad cursor, and leave request-specific validation before begin(). */
static VaultResult prepare_page(const Principal *p, unsigned capability, uint32_t cursor,
                                uint32_t limit, size_t *count, uint32_t *next) {
    *count = 0;
    *next = 0;
    if (!allowed(p, capability)) {
        return VAULT_DENIED;
    }
    return cursor > limit ? VAULT_INVALID : VAULT_OK;
}

VaultResult vault_boards(Vault *v, const Principal *p, uint32_t cursor, VaultBoard out[8],
                         size_t *count, uint32_t *next) {
    VaultResult r = prepare_page(p, CAP_VAULT_READ, cursor, FILE_BOARDS, count, next);
    if (r != VAULT_OK) {
        return r;
    }
    int fd;
    r = begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    if (!v->board_count) {
        if (!cursor) {
            memset(out, 0, sizeof(*out));
            board_summary(NULL, out);
            out->can_upload = allowed(p, CAP_VAULT_UPLOAD);
            *count = 1;
        }
    } else {
        const unsigned *order = board_order(v);
        unsigned i = cursor ? cursor - 1 : 0;
        for (; i < v->board_count && *count < 8; i++) {
            unsigned index = order[i];
            if (!board_allows_at(v, p, index, 0)) {
                continue;
            }
            VaultBoard *b = &out[(*count)++];
            memset(b, 0, sizeof(*b));
            board_summary(&v->boards[index], b);
            b->can_upload = allowed(p, CAP_VAULT_UPLOAD) && board_allows_at(v, p, index, 1);
        }
        *next = i < v->board_count ? i + 1 : 0;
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
 * audit records are a sorted index of every assigned ID: apply_entry_record
 * normalizes the tags and accepts each new ID only once, in increasing order.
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

/* Under the index lock, a reserved ID need not have a published entry.
 * Keep hidden and reclaimed entries for callers that need them. The borrowed
 * cell expires on another file lookup, guard callback, write or unlock. */
static const FileState *indexed_file(Vault *v, uint32_t id) {
    if (!id || id > v->last) {
        return NULL;
    }
    const FileState *file = vault_file(v, id);
    return file->entry.id ? file : NULL;
}

/* For a reader with CAP_VAULT_READ, missing and inaccessible files look alike. */
static const FileState *visible_file(Vault *v, const Principal *p, uint32_t id) {
    const FileState *file = indexed_file(v, id);
    if (!file || file->hidden || !board_allows(v, p, file->entry.category, 0)) {
        return NULL;
    }
    return file;
}

static const VaultEntry *visible_entry(Vault *v, const Principal *p, uint32_t id) {
    const FileState *file = visible_file(v, p, id);
    return file ? &file->entry : NULL;
}

/* A page can be empty and still have a continuation. Count every ID
 * against the scan budget, but only copy visible matches under the lock.
 */
static VaultResult file_page(Vault *v, const Principal *p, uint32_t cursor,
                             const VaultFilter *filter, VaultEntry out[VAULT_PAGE_ENTRIES],
                             size_t *count, uint32_t *next) {
    VaultResult result = prepare_page(p, CAP_VAULT_READ, cursor, VAULT_ID_MAX, count, next);
    if (result != VAULT_OK) {
        return result;
    }
    if (filter->kind == VAULT_FILTER_SEARCH &&
        (!filter->query || !vault_text_valid(filter->query, 80, 1) ||
         (filter->category && !vault_category_valid(filter->category)))) {
        return VAULT_INVALID;
    }
    int fd;
    result = begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    uint32_t id = cursor ? cursor : 1;
    unsigned scanned = 0;
    for (; id <= v->last && *count < VAULT_PAGE_ENTRIES && scanned < VAULT_SCAN_IDS;
         id++, scanned++) {
        const VaultEntry *entry = visible_entry(v, p, id);
        if (entry && vault_filter_matches(filter, entry, v->board_count != 0)) {
            out[(*count)++] = *entry;
        }
    }
    *next = id <= v->last ? id : 0;
    CLOSE(fd);
    return VAULT_OK;
}

VaultResult vault_search_field(Vault *v, const Principal *p, uint32_t cursor, const char *query,
                               const char *category, VaultSearchField field, VaultEntry out[8],
                               size_t *count, uint32_t *next) {
    const VaultFilter filter = {
        .kind = VAULT_FILTER_SEARCH, .category = category, .query = query, .field = field};
    return file_page(v, p, cursor, &filter, out, count, next);
}

VaultResult vault_search(Vault *v, const Principal *p, uint32_t cursor, const char *query,
                         const char *category, VaultEntry out[8], size_t *count, uint32_t *next) {
    return vault_search_field(v, p, cursor, query, category, VAULT_SEARCH_ALL, out, count, next);
}
VaultResult vault_news(Vault *v, const Principal *p, uint32_t cursor, uint64_t since,
                       VaultEntry out[8], size_t *count, uint32_t *next) {
    return vault_news_in(v, p, cursor, since, NULL, out, count, next);
}
VaultResult vault_news_in(Vault *v, const Principal *p, uint32_t cursor, uint64_t since,
                          const char *category, VaultEntry out[8], size_t *count, uint32_t *next) {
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

VaultResult vault_restore(Vault *v, const Principal *p, uint32_t id) {
    if (!allowed_or_manager(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!id || id > VAULT_ID_MAX) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    const FileState *file = indexed_file(v, id);
    if (!file || file->deleted) {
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
VaultResult vault_list(Vault *v, const Principal *p, uint32_t cursor, VaultEntry out[8],
                       size_t *count, uint32_t *next) {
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
    uint32_t end = start;
    while (end <= v->last && end - start < VAULT_SCAN_IDS) {
        const VaultEntry *entry = visible_entry(v, p, end++);
        if (entry) {
            vault_category_collect(&window, entry);
        }
    }
    size_t remaining = window.used;
    VaultFileRange earlier = file_range(v, 1, start);
    uint32_t id;
    while (remaining && next_file_id(v, &earlier, &id)) {
        VaultCategory *row = visible_category(v, p, id, window.rows, window.used);
        if (row && row->count) {
            row->count = 0;
            remaining--;
        }
    }
    uint32_t resume = end;
    size_t count = vault_category_select(&window, out, &resume);
    *next = resume <= v->last ? resume : 0;
    VaultFileRange later = file_range(v, end, v->last + 1);
    while (count && next_file_id(v, &later, &id)) {
        VaultCategory *row = visible_category(v, p, id, out, count);
        if (row) {
            row->count++;
        }
    }
    return count;
}

VaultResult vault_categories(Vault *v, const Principal *p, uint32_t cursor, VaultCategory out[8],
                             size_t *count, uint32_t *next) {
    VaultResult r = prepare_page(p, CAP_VAULT_READ, cursor, VAULT_ID_MAX, count, next);
    if (r != VAULT_OK) {
        return r;
    }
    int fd;
    r = begin(v, &fd);
    if (r == VAULT_OK) {
        *count = category_page(v, p, cursor ? cursor : 1, out, next);
        CLOSE(fd);
    }
    return r;
}

VaultResult vault_audit(Vault *v, const Principal *p, uint32_t cursor, VaultEvent out[4],
                        size_t *count, uint32_t *next) {
    VaultResult r = prepare_page(p, CAP_VAULT_MANAGE, cursor, VAULT_ID_MAX, count, next);
    if (r != VAULT_OK) {
        return r;
    }
    int fd;
    r = begin(v, &fd);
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

typedef struct {
    const char *name; /* NULL when hiding, "" for the root. */
    int index;        /* -1 when no catalog lookup is needed. */
} FileDestination;

/* Resolve once under the journal lock. Each caller determines when a missing
 * destination takes precedence over a missing or hidden source file. */
static int resolve_destination(const Vault *v, const char *name, FileDestination *dest) {
    dest->name = name;
    dest->index = -1;
    if (!name || !v->board_count) {
        return 1;
    }
    dest->index = board_index(v, name);
    return dest->index >= 0;
}

static int manages_file_boards(const Vault *v, const Principal *p, const char *source,
                               const FileDestination *dest) {
    if (!board_manage(v, p, source)) {
        return 0;
    }
    if (!dest->name) {
        return 1;
    }
    return v->board_count ? dest->index >= 0 && board_manage_at(v, p, dest->index)
                          : board_manage(v, p, dest->name);
}

static VaultResult change(Vault *v, const Principal *p, uint32_t id, const char *category) {
    if (!allowed_or_manager(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!id || id > VAULT_ID_MAX || (category && !vault_category_valid(category))) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    FileDestination dest;
    if (!resolve_destination(v, category, &dest)) {
        CLOSE(fd);
        return VAULT_INVALID;
    }
    const FileState *file = indexed_file(v, id);
    if (!file || (category && file->hidden)) {
        r = VAULT_NOT_FOUND;
    } else if (!manages_file_boards(v, p, file->entry.category, &dest)) {
        r = VAULT_DENIED;
    } else if (category ? strcmp(category, file->entry.category) != 0 : !file->hidden) {
        r = write_event(v, fd, category ? 'C' : 'H', id, live_origin(p), category ? category : "");
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_category(Vault *v, const Principal *p, uint32_t id, const char *category) {
    return category ? change(v, p, id, category) : VAULT_INVALID;
}
typedef struct {
    int index_fd;
    int blob_fd;
    const FileState *file;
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
    if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!id || id > VAULT_ID_MAX) {
        return VAULT_INVALID;
    }
    VaultResult r = begin(v, &reader->index_fd);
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
    size_t n = reader.file->entry.size - offset;
    if (n > limit) {
        n = limit;
    }
    if (SEEK(reader.blob_fd, offset, SEEK_SET) < 0 || !io_all(reader.blob_fd, out, n, 0)) {
        r = VAULT_STORAGE;
    } else {
        *count = n;
    }
    close_reader(&reader);
    return r;
}

VaultResult vault_hide(Vault *v, const Principal *p, uint32_t id) {
    return change(v, p, id, NULL);
}
static void part_path(Vault *v, uint32_t id, char out[4096]) {
    snprintf(out, 4096, "%s/%08u.part", v->root, id);
}
static int file_size(const char *name, uint64_t *size) {
    int fd = regular_open(name, O_RDONLY);
    if (fd < 0)
        return errno == ENOENT ? 0 : -1;
    struct STAT st;
    int ok = !FSTAT(fd, &st) && st.st_size >= 0;
    CLOSE(fd);
    if (!ok)
        return -1;
    *size = (uint64_t)st.st_size;
    return 1;
}

/* The directory scan already includes every numbered file, even orphaned
 * parts. Only add the unreceived portion of each live reservation. */
static VaultResult count_reserved_bytes(Vault *v, VaultUsage *usage) {
    for (unsigned i = 0; i < v->active_uploads; i++) {
        uint32_t id = v->active_ids[i];
        uint32_t reserved = vault_file(v, id)->upload.size;
        char file[4096];
        uint64_t bin = 0;
        uint64_t part = 0;
        path(v, file, id);
        int b = file_size(file, &bin);
        part_path(v, id, file);
        int t = file_size(file, &part);
        if (b < 0 || t < 0 || !vault_usage_reservation(usage, reserved, bin, part)) {
            return VAULT_STORAGE;
        }
    }
    return VAULT_OK;
}

/* Match the minimum eight-digit width produced by path() and part_path().
 * Keep zero and out-of-policy uint32_t IDs distinct from unrelated files:
 * those names must still stop the allocation. */
static int payload_number(const char *name, uint32_t *number) {
    uint32_t value;
    const char *suffix = decimal_prefix(name, 0, UINT32_MAX, &value);
    if (!suffix || (strcmp(suffix, ".bin") && strcmp(suffix, ".part"))) {
        return 0;
    }
    size_t digits = (size_t)(suffix - name);
    if (digits < 8 || (digits > 8 && name[0] == '0')) {
        return 0;
    }
    *number = value;
    return 1;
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
    DIR *dir = opendir(v->root);
    if (!dir) {
        return VAULT_STORAGE;
    }
    struct dirent *de;
    VaultResult result = VAULT_OK;
    while ((de = readdir(dir)) != NULL) {
        uint32_t number;
        if (!payload_number(de->d_name, &number)) {
            continue;
        }
        char file[4096];
        uint64_t bytes = 0;
        snprintf(file, sizeof(file), "%s/%s", v->root, de->d_name);
        if (!number || number > VAULT_ID_MAX || file_size(file, &bytes) != 1 ||
            !vault_usage_payload(&usage, number, bytes)) {
            result = VAULT_STORAGE;
            break;
        }
    }
    closedir(dir);
    if (result == VAULT_OK) {
        result = count_reserved_bytes(v, &usage);
    }
    if (result != VAULT_OK) {
        return result;
    }
    return vault_quota_next(&v->quota, &usage, size, id) ? VAULT_OK : VAULT_LIMIT;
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
    int exists = file_size(file, &size);
    return exists == 0 || (exists == 1 && !remove(file));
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
    char file[4096];
    if (removal == REMOVE_ACTIVE_UPLOAD) {
        part_path(v, id, file);
        if (!remove_staged(file)) {
            return VAULT_STORAGE;
        }
    }
    if (!path(v, file, id)) {
        return VAULT_STORAGE;
    }
    return remove_and_sync(v, file);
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
    char dest[4096];
    if (!path(v, dest, entry->id)) {
        return VAULT_STORAGE;
    }
    int target = regular_open(dest, O_WRONLY | O_CREAT | O_EXCL);
    if (target < 0) {
        return VAULT_STORAGE;
    }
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
    VaultResult result = VAULT_STORAGE;
    if (ok && dir_sync(v)) {
        if (operation == PAYLOAD_IMPORT) {
            memcpy(entry->sha256, sum, sizeof(sum));
        }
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

VaultResult vault_import(Vault *v, const Principal *p, const char *source, const char *name,
                         const char *description, VaultEntry *out) {
    return vault_import_in(v, p, source, name, description, "", out);
}
VaultResult vault_import_in(Vault *v, const Principal *p, const char *source, const char *name,
                            const char *description, const char *category, VaultEntry *out) {
    if (!allowed(p, CAP_VAULT_MANAGE))
        return VAULT_DENIED;
    VaultEntry e = {0};
    if (!vault_board_path_valid(category) || !prepare_entry(&e, p, name, description, category)) {
        return VAULT_INVALID;
    }
    int source_fd = regular_open(source, O_RDONLY);
    struct STAT source_stat;
    if (source_fd < 0)
        return VAULT_STORAGE;
    if (FSTAT(source_fd, &source_stat) || source_stat.st_size < 0 ||
        (uint64_t)source_stat.st_size > ln_limit("FILE", VAULT_MAX_BYTES)) {
        CLOSE(source_fd);
        return VAULT_LIMIT;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        CLOSE(source_fd);
        return r;
    }
    if (v->board_count && board_index(v, category) < 0) {
        CLOSE(fd);
        CLOSE(source_fd);
        return VAULT_INVALID;
    }
    r = allocate_file_id(v, IMPORT_EVENTS, (uint32_t)source_stat.st_size, &e.id);
    if (r != VAULT_OK) {
        goto done;
    }
    e.size = (uint32_t)source_stat.st_size;
    e.created = timestamp();
    r = publish_payload(v, PAYLOAD_IMPORT, source_fd, fd, &e);
    if (r == VAULT_OK)
        *out = e;
done:
    CLOSE(fd);
    CLOSE(source_fd);
    return r;
}

VaultResult vault_upload_start(Vault *v, const Principal *p, uint32_t size,
                               const unsigned char hash[32], const char *name,
                               const char *description, uint32_t *id) {
    return vault_upload_start_in(v, p, size, hash, name, description, "", id);
}
VaultResult vault_upload_start_in(Vault *v, const Principal *p, uint32_t size,
                                  const unsigned char hash[32], const char *name,
                                  const char *description, const char *category, uint32_t *id) {
    if (size > ln_limit("FILE", 1073741824u))
        return VAULT_LIMIT;
    *id = 0;
    if (!allowed(p, CAP_VAULT_UPLOAD))
        return VAULT_DENIED;
    if (size > VAULT_MAX_BYTES)
        return VAULT_LIMIT;
    VaultEntry e = {0};
    if (!vault_board_path_valid(category) || !hash ||
        !prepare_entry(&e, p, name, description, category)) {
        return VAULT_INVALID;
    }
    e.size = size;
    memcpy(e.sha256, hash, sizeof(e.sha256));
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (!upload_destination(v, p, category)) {
        CLOSE(fd);
        return VAULT_DENIED;
    }
    unsigned own = active_by_subject(v, p->subject);
    if (v->active_uploads >= VAULT_UPLOADS || own >= VAULT_UPLOADS_PER_SUBJECT) {
        r = VAULT_LIMIT;
    } else {
        r = allocate_file_id(v, UPLOAD_EVENTS, size, &e.id);
    }
    if (r == VAULT_OK) {
        e.created = timestamp();
        r = append(v, fd, &e, VAULT_RESERVATION);
        if (r == VAULT_OK)
            *id = e.id;
    }
    CLOSE(fd);
    return r;
}

typedef enum { UPLOAD_OWNER, UPLOAD_OWNER_OR_MANAGER } UploadScope;

/* Called under the vault lock. Only success returns a borrowed cell. Consume it
 * before another file lookup, a guard callback or a journal write can evict it.
 * Management access applies to status and cancellation only. */
static VaultResult upload_access(Vault *v, const Principal *p, uint32_t id, UploadScope scope,
                                 const FileState **out) {
    if (!id || id > VAULT_ID_MAX) {
        return VAULT_INVALID;
    }
    const FileState *file = id <= v->last ? vault_file(v, id) : NULL;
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
            !board_allows(v, p, category, 1)) {
            return VAULT_DENIED;
        }
    }
    *out = file;
    return VAULT_OK;
}

typedef struct {
    int index_fd;
    const FileState *reservation;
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

typedef struct {
    char name[4096];
    uint64_t size;
    int staged;
} UploadSource;

/* Under the index lock, prefer the numbered payload even if the partial
 * file still exists. Only absence permits falling back to the partial file. */
static int locate_upload(Vault *v, uint32_t id, UploadSource *source) {
    path(v, source->name, id);
    source->size = 0;
    source->staged = file_size(source->name, &source->size);
    if (!source->staged) {
        part_path(v, id, source->name);
    }
    return source->staged >= 0;
}

/* Never recreate a staged payload. The caller owns a successful descriptor. */
static int open_upload_source(const UploadSource *source, int create_part) {
    int fd = regular_open(source->name, O_RDWR);
    if (fd < 0 && errno == ENOENT && !source->staged && create_part) {
        fd = regular_open(source->name, O_RDWR | O_CREAT | O_EXCL);
    }
    return fd;
}

static VaultResult received(Vault *v, uint32_t id, uint32_t reserved, uint32_t *size) {
    UploadSource source;
    if (!locate_upload(v, id, &source)) {
        return VAULT_STORAGE;
    }
    if (!source.staged && file_size(source.name, &source.size) < 0) {
        return VAULT_STORAGE;
    }
    if (source.size > reserved) {
        return VAULT_STORAGE;
    }
    *size = (uint32_t)source.size;
    return VAULT_OK;
}

VaultResult vault_upload_status(Vault *v, const Principal *p, uint32_t id, VaultUpload *out) {
    if (!allowed_or_manager(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    LockedUpload locked;
    VaultResult result = lock_upload(v, p, id, UPLOAD_OWNER_OR_MANAGER, &locked);
    if (result != VAULT_OK) {
        return result;
    }
    const FileState *reservation = locked.reservation;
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
    if (!locate_upload(v, id, &source)) {
        return VAULT_STORAGE;
    }
    if (source.staged) {
        return VAULT_INVALID;
    }
    int blob = open_upload_source(&source, 1);
    if (blob < 0) {
        return VAULT_STORAGE;
    }
    struct STAT st;
    if (FSTAT(blob, &st) || st.st_size < 0 || st.st_size > reserved) {
        CLOSE(blob);
        return VAULT_STORAGE;
    }
    part->fd = blob;
    part->size = (uint32_t)st.st_size;
    return VAULT_OK;
}

/* The requested range fits the reservation. Compare overlap in place before
 * rechecking the guard, even on a complete retry with no new bytes to write. */
static VaultResult write_upload_suffix(Vault *v, UploadPart part, uint32_t offset,
                                       const unsigned char *bytes, size_t count, uint32_t *out) {
    if (offset > part.size) {
        return VAULT_INVALID;
    }
    size_t prefix = part.size - offset;
    if (prefix > count) {
        prefix = count;
    }
    unsigned char previous[VAULT_BLOCK];
    if (SEEK(part.fd, offset, SEEK_SET) < 0 || !io_all(part.fd, previous, prefix, 0)) {
        return VAULT_STORAGE;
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

/* Only the current publisher can use the non-manager path. The calling
 * operation checks its own capabilities before applying board permissions. */
static int publisher_access(Vault *v, const Principal *p, const VaultEntry *entry,
                            int require_read) {
    return !strcmp(entry->publisher, p->subject) &&
           (!require_read || board_allows(v, p, entry->category, 0)) &&
           board_allows(v, p, entry->category, 1);
}

/* Record deletion first. Recheck permissions even when retrying just the
 * cleanup. The borrowed file must not be used after writing the event. */
static VaultResult reclaim_locked(Vault *v, int fd, const Principal *p, uint32_t id) {
    const FileState *file = indexed_file(v, id);
    if (!file) {
        return VAULT_NOT_FOUND;
    }
    const VaultEntry *entry = &file->entry;
    if (!board_manage(v, p, entry->category) &&
        (!allowed(p, CAP_VAULT_READ) || !publisher_access(v, p, entry, 1))) {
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
    if (!allowed_or_manager(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    if (!id || id > VAULT_ID_MAX) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = begin(v, &fd);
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
    if (!allowed_or_manager(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    LockedUpload locked;
    VaultResult result = lock_upload(v, p, id, UPLOAD_OWNER_OR_MANAGER, &locked);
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
    struct STAT st;
    if (FSTAT(blob, &st)) {
        return VAULT_STORAGE;
    }
    if (st.st_size != upload->size) {
        return VAULT_INVALID;
    }
    VaultResult r = check_payload(v, PAYLOAD_UPLOAD, blob, -1, upload->size, upload->sha256);
    if (r != VAULT_OK) {
        return r;
    }
    return SYNC(blob) ? VAULT_STORAGE : VAULT_OK;
}

static int link_upload(Vault *v, uint32_t id, const char *part) {
    char file[4096];
    path(v, file, id);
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
    if (!locate_upload(v, id, &source)) {
        return VAULT_STORAGE;
    }
    int blob = open_upload_source(&source, !upload->size);
    if (blob < 0) {
        return VAULT_STORAGE;
    }
    VaultResult r = verify_upload(v, blob, upload);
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
    if (source.staged) {
        part_path(v, id, source.name);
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
    if (board_manage(v, p, entry->category)) {
        return 1;
    }
    if (kind != VAULT_EDIT_DESCRIPTION && kind != VAULT_EDIT_ASCII) {
        return 0;
    }
    return publisher_access(v, p, entry, kind == VAULT_EDIT_DESCRIPTION);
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
    if (!id || id > VAULT_ID_MAX || !vault_property_valid(kind, value)) {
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
    const FileState *file = indexed_file(v, id);
    if (!file || file->deleted) {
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
        const FileState *file = vault_file(v, id);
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
    int index = board_index(v, name);
    if (index < 0) {
        return VAULT_NOT_FOUND;
    }
    int scope = kind == 'o' ? board_parent_index(v, (unsigned)index) : index;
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
    /* Legacy quota accounting uses 236 bytes per fragment, independent of
     * how live or snapshot records are actually split. */
    enum { RESERVED_GUIDE_BYTES = 236 };
    size_t needed = 1;
    if (kind == 'i') {
        needed = 2 + (strlen(value) + RESERVED_GUIDE_BYTES - 1) / RESERVED_GUIDE_BYTES;
    }
    if (!event_room(v, needed)) {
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

/** Emit a board before any child so replay can resolve its parent. */
static VaultResult snapshot_board(Vault *copy, int out, uint32_t id, const FileBoard *board) {
    char text[241];
    const VaultPolicy *policy = &board->policy;
    vault_policy_format(text, policy->name, policy->read, policy->upload);
    VaultResult r = write_event(copy, out, 'B', 0, snapshot_origin, text);
    if (r == VAULT_OK && *board->display) {
        r = write_event(copy, out, 'n', id, snapshot_origin, board->display);
    }
    if (r == VAULT_OK && *board->sigop) {
        r = write_event(copy, out, 'o', id, snapshot_origin, board->sigop);
    }
    if (r == VAULT_OK && *board->password) {
        r = write_event(copy, out, 'p', id, snapshot_origin, board->password);
    }
    if (r == VAULT_OK) {
        if (!vault_layout_format(text, &board->layout)) {
            return VAULT_STORAGE;
        }
        r = write_event(copy, out, 'v', id, snapshot_origin, text);
    }
    if (r == VAULT_OK && *board->info) {
        r = write_guide(copy, out, id, snapshot_origin, board->info, VAULT_GUIDE_SNAPSHOT);
    }
    return r;
}

/** Append the initial record from a separate, locked source index. Direct
 * publications and unfinished reservations already have the required fields.
 * Only a committed upload combines current metadata with the reservation's
 * original publisher and time. Replay applies the commit and owner change later. */
static VaultResult snapshot_registration(Vault *copy, int out, const FileState *file) {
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

/* Only the destination index may be updated while file is borrowed. */
static VaultResult snapshot_file(Vault *copy, int out, uint32_t id, const FileState *file) {
    if (!file->entry.id && !file->upload.id) {
        return VAULT_OK;
    }
    VaultResult r = snapshot_registration(copy, out, file);
    if (r == VAULT_OK && *file->protocol) {
        r = write_event(copy, out, 'Q', id, snapshot_origin, file->protocol);
    }
    if (r == VAULT_OK && file->state == VAULT_UPLOAD_COMMITTED) {
        EventOrigin commit = {.actor = file->upload.publisher, .at = file->entry.created};
        r = write_event(copy, out, 'P', id, commit, "");
    }
    if (r == VAULT_OK && file->state == VAULT_UPLOAD_CANCELLED) {
        EventOrigin cancel = {.actor = file->upload.publisher, .at = 0};
        r = write_event(copy, out, 'X', id, cancel, "");
    }
    if (r != VAULT_OK || !file->entry.id) {
        return r;
    }
    if (file->upload.id && strcmp(file->upload.publisher, file->entry.publisher)) {
        r = write_event(copy, out, 'O', id, snapshot_origin, file->entry.publisher);
    }
    if (r == VAULT_OK && file->entry.ascii) {
        r = write_event(copy, out, 'T', id, snapshot_origin, "1");
    }
    if (r == VAULT_OK && (file->deleted || file->hidden)) {
        r = write_event(copy, out, file->deleted ? 'F' : 'H', id, snapshot_origin, "");
    }
    return r;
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
    if (!copy) {
        CLOSE(out);
        CLOSE(input);
        return VAULT_STORAGE;
    }
    copy->quota = (VaultQuota){VAULT_ID_MAX, VAULT_ID_MAX, UINT64_MAX};
    if (!write_index_header(out)) {
        r = VAULT_STORAGE;
    }
    for (unsigned i = 0; r == VAULT_OK && i < v->board_count; i++) {
        r = snapshot_board(copy, out, i + 1, &v->boards[i]);
    }
    VaultFileRange files = file_range(v, 1, v->last + 1);
    uint32_t id;
    while (r == VAULT_OK && next_file_id(v, &files, &id)) {
        r = snapshot_file(copy, out, id, vault_file(v, id));
    }
    if (r == VAULT_OK &&
        (copy->last != v->last || copy->active_uploads != v->active_uploads ||
         memcmp(copy->active_ids, v->active_ids, v->active_uploads * sizeof(v->active_ids[0])) ||
         SYNC(out))) {
        r = VAULT_STORAGE;
    }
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

VaultResult vault_unlock(Vault *v, const Principal *p, const char *name, const char *password,
                         uint32_t *id, uint32_t *revision) {
    if (!allowed(p, CAP_VAULT_READ) || strlen(password) > BOARD_PASSWORD_MAX_BYTES) {
        return VAULT_DENIED;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    int i = board_index(v, name);
    if (i < 0 || !v->boards[i].revision)
        r = VAULT_NOT_FOUND;
    else {
        unsigned char salt[BOARD_PASSWORD_SALT], expected[BOARD_PASSWORD_HASH];
        FileBoard *b = &v->boards[i];
        for (unsigned j = 0; j < 48; j++) {
            unsigned x;
            const char *s = b->password + (j < 16 ? j * 2 : 33 + (j - 16) * 2);
            if (sscanf(s, "%2x", &x) != 1) {
                CLOSE(fd);
                return VAULT_STORAGE;
            }
            if (j < 16)
                salt[j] = (unsigned char)x;
            else
                expected[j - 16] = (unsigned char)x;
        }
        BoardPasswordResult status = board_password_check(password, salt, expected);
        if (status == BOARD_PASSWORD_OK) {
            *id = (uint32_t)i + 1;
            *revision = b->revision;
        } else {
            r = status == BOARD_PASSWORD_INVALID ? VAULT_DENIED : VAULT_STORAGE;
        }
    }
    CLOSE(fd);
    return r;
}

int vault_log_policy(Vault *v, uint32_t file, unsigned *board, unsigned *keep) {
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return 0;
    const FileState *state = indexed_file(v, file);
    int i = state ? board_index(v, state->entry.category) : -1;
    *board = i >= 0 ? (unsigned)i + 1 : 0;
    *keep = i >= 0 ? v->boards[i].layout.keep : 0;
    CLOSE(fd);
    return 1;
}

/* Under the index lock, copy the source metadata before quota accounting
 * can evict the borrowed file. Never use the new ID to open the source. */
static VaultResult prepare_copy(Vault *v, const Principal *p, uint32_t id, const char *category,
                                VaultEntry *copy) {
    const FileState *file = indexed_file(v, id);
    if (!file || file->hidden) {
        return VAULT_NOT_FOUND;
    }
    *copy = file->entry;
    FileDestination dest;
    if (!resolve_destination(v, category, &dest) ||
        !manages_file_boards(v, p, copy->category, &dest) ||
        (dest.index >= 0 && !board_allows_at(v, p, (unsigned)dest.index, 1))) {
        return VAULT_DENIED;
    }
    if (copy->size > ln_limit("FILE", VAULT_MAX_BYTES)) {
        return VAULT_LIMIT;
    }
    return allocate_file_id(v, COPY_EVENTS, copy->size, &copy->id);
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
    VaultEntry copy;
    result = prepare_copy(v, p, id, category, &copy);
    if (result != VAULT_OK) {
        CLOSE(fd);
        return result;
    }
    int source = open_payload(v, id, NULL);
    if (source < 0) {
        CLOSE(fd);
        return VAULT_STORAGE;
    }
    strcpy(copy.category, category);
    result = publish_payload(v, PAYLOAD_COPY, source, fd, &copy);
    /* Once published, a later metadata failure must never remove the payload. */
    if (result == VAULT_OK) {
        result = write_event(v, fd, 'Q', copy.id, live_origin(p), "COPY");
    }
    if (result == VAULT_OK && copy.ascii) {
        result = write_event(v, fd, 'T', copy.id, live_origin(p), "1");
    }
    if (result == VAULT_OK) {
        *out = copy;
    }
    CLOSE(source);
    CLOSE(fd);
    return result;
}

/* Under the index lock, check the original uploader before comparing labels.
 * A retry must succeed even when only the reserved outcome slot remains. */
static VaultResult log_upload_protocol(Vault *v, int fd, const Principal *p, uint32_t id,
                                       const char *protocol) {
    if (!id || id > v->last) {
        return VAULT_NOT_FOUND;
    }
    const FileState *file = vault_file(v, id);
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
    if (!protocol_fits(protocol) || !vault_category_valid(protocol)) {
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
