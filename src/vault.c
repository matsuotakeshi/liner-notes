#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "record_bytes.h"
#include "group_bits.h"
#include "runtime_limits.h"
#include "vault.h"
#include "vault_filter.h"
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
#include <openssl/evp.h>
#include <openssl/rand.h>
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
#define ROW 640
#define FILE_BOARDS 1024
typedef struct {
    int deny;
    unsigned level;
    uint32_t groups[4];
} FileAcl;
typedef struct {
    char name[49], read[65], upload[65], display[81], info[8193], sigop[80];
    FileAcl r, w;
    char password[98];
    uint32_t revision;
    unsigned menu, order, keep;
} FileBoard;
typedef struct {
    VaultEntry entry, upload;
    unsigned char state, hidden, deleted;
    char protocol[12];
} FileState;
struct Vault {
    char root[3500];
    uint32_t last;
    FileBoard boards[FILE_BOARDS];
    unsigned board_count;
    unsigned info_pending, info_length;
    char info_body[8193], info_actor[80];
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
    uint32_t file_limit, event_limit;
    uint64_t byte_limit;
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
static int digest(const void *p, size_t n, unsigned char out[32]) {
    unsigned len = 0;
    return EVP_Digest(p, n, out, &len, EVP_sha256(), NULL) == 1 && len == 32;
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
static int text_ok(const char *s, size_t maximum, int empty) {
    size_t n = strlen(s);
    if (n > maximum || (!empty && !n))
        return 0;
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < n;) {
        unsigned c = p[i], len = c < 128                  ? 1
                                 : c >= 0xc2 && c <= 0xdf ? 2
                                 : c >= 0xe0 && c <= 0xef ? 3
                                 : c >= 0xf0 && c <= 0xf4 ? 4
                                                          : 0;
        if (!len || i + len > n)
            return 0;
        unsigned cp = len == 1 ? c : c & ((1u << (7 - len)) - 1);
        for (unsigned j = 1; j < len; j++) {
            if ((p[i + j] & 0xc0) != 0x80)
                return 0;
            cp = (cp << 6) | (p[i + j] & 63);
        }
        if (cp < 32 || (cp >= 127 && cp <= 159) || (len == 3 && cp < 2048) ||
            (len == 4 && cp < 65536) || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            return 0;
        i += len;
    }
    return 1;
}
static int guide_ok(const char *s) {
    size_t n = strlen(s);
    if (n > 8192)
        return 0;
    char copy[8193];
    memcpy(copy, s, n + 1);
    for (size_t i = 0; i < n; i++)
        if (copy[i] == '\r' || copy[i] == '\n' || copy[i] == '\t')
            copy[i] = ' ';
    return text_ok(copy, 8192, 1);
}
static int allowed(const Principal *p, unsigned cap) {
    return p && text_ok(p->subject, 79, 0) && (p->capabilities & cap) == cap;
}
/* Policies receive provider claims only; this module never opens members.dat. */
static int board_path(const char *s) {
    if (!text_ok(s, 48, 1) || !strcmp(s, "-") || strpbrk(s, "|\\:\t"))
        return 0;
    if (!*s)
        return 1;
    const char *p = s;
    while (*p) {
        const char *end = strchr(p, '/');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (!n || (n == 1 && *p == '.') || (n == 2 && !memcmp(p, "..", 2)))
            return 0;
        if (!end)
            break;
        p = end + 1;
        if (!*p)
            return 0;
    }
    return 1;
}
static int acl_parse(const char *text, FileAcl *out) {
    memset(out, 0, sizeof(*out));
    if (!strcmp(text, "all") || !strcmp(text, "member"))
        return 1;
    if (!strcmp(text, "none")) {
        out->deny = 1;
        return 1;
    }
    if (!*text || strlen(text) > 64)
        return 0;
    int level = 0;
    const char *p = text;
    while (*p) {
        char kind = *p++;
        unsigned n = 0, digits = 0;
        if (kind != 'l' && kind != 'g')
            return 0;
        while (*p >= '0' && *p <= '9') {
            n = n * 10 + (unsigned)(*p++ - '0');
            if (++digits > 3 || n > 100)
                return 0;
        }
        if (!digits)
            return 0;
        if (kind == 'l') {
            if (level++ || n > 5)
                return 0;
            out->level = n;
        } else if (!group_bits_insert(out->groups, n)) {
            return 0;
        }
        if (!*p)
            break;
        if (*p++ != '+' || !*p)
            return 0;
    }
    return 1;
}
static int board_index(Vault *v, const char *name) {
    for (unsigned i = 0; i < v->board_count; i++)
        if (!strcmp(v->boards[i].name, name))
            return (int)i;
    return -1;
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

static int policy_parse(Vault *v, const char *text, FileBoard *out, int *index) {
    char copy[241];
    if (strlen(text) > 240)
        return 0;
    strcpy(copy, text);
    char *read = strchr(copy, '|');
    if (!read)
        return 0;
    *read++ = 0;
    char *upload = strchr(read, '|');
    if (!upload)
        return 0;
    *upload++ = 0;
    const char *name = !strcmp(copy, "-") ? "" : copy;
    if (!board_path(name) || strlen(read) > 64 || strlen(upload) > 64 ||
        !acl_parse(read, &out->r) || !acl_parse(upload, &out->w))
        return 0;
    if (*name) {
        char parent[49];
        strcpy(parent, name);
        board_parent(parent);
        if (board_index(v, parent) < 0)
            return 0;
    }
    *index = board_index(v, name);
    if (*index < 0 && v->board_count == FILE_BOARDS)
        return 0;
    strcpy(out->name, name);
    strcpy(out->read, read);
    strcpy(out->upload, upload);
    return 1;
}
static int acl_allows(const FileAcl *a, const Principal *p) {
    if (a->deny || p->level > 5 || p->level < a->level)
        return 0;
    for (unsigned i = 0; i < 4; i++) {
        uint32_t word = i ? p->group_high[i - 1] : p->groups;
        if ((word & a->groups[i]) != a->groups[i])
            return 0;
    }
    return 1;
}
/** Delegating a SIGOP requires authority on a strict ancestor. Other board
 * management operations also accept a grant on the named board itself.
 */
static int sigop_grant(const Vault *v, const Principal *p, const char *name, int ancestor_only) {
    for (unsigned i = 0; i < v->board_count; i++) {
        const FileBoard *board = &v->boards[i];
        if ((!ancestor_only || strcmp(name, board->name)) &&
            vault_category_under(name, board->name) && *board->sigop &&
            !strcmp(board->sigop, p->subject)) {
            return 1;
        }
    }
    return 0;
}

static int board_manage(Vault *v, const Principal *p, const char *name) {
    return allowed(p, CAP_VAULT_MANAGE) ||
           (allowed(p, CAP_VAULT_READ) && sigop_grant(v, p, name, 0));
}

/* Use the catalog index, never the sorted page position, for password grants. */
static int board_allows_at(Vault *v, const Principal *p, unsigned index, int upload) {
    const FileBoard *board = &v->boards[index];
    if (upload && board->menu) {
        return 0;
    }
    if (board_manage(v, p, board->name)) {
        return 1;
    }
    if (upload && !acl_allows(&board->w, p)) {
        return 0;
    }
    char parent[49];
    strcpy(parent, board->name);
    for (;;) {
        if (!acl_allows(&board->r, p) ||
            (board->revision && p->vault_grants[index + 1] != board->revision)) {
            return 0;
        }
        if (!*parent) {
            return 1;
        }
        board_parent(parent);
        int ancestor = board_index(v, parent);
        if (ancestor < 0) {
            return 0;
        }
        index = (unsigned)ancestor;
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
    return index < 0 ? board_manage(v, p, name) : board_allows_at(v, p, (unsigned)index, upload);
}

static int upload_destination(Vault *v, const Principal *p, const char *name) {
    if (!v->board_count) {
        return 1;
    }
    int index = board_index(v, name);
    return index >= 0 && board_allows_at(v, p, (unsigned)index, 1);
}

static int file_name_ok(const char *name) {
    return text_ok(name, 100, 0) && strcmp(name, ".") && strcmp(name, "..") &&
           !strpbrk(name, "/\\:");
}

/* New entries do not have a file ID yet. Journal replay checks the stored
 * ID and size separately before accepting these same text fields. */
static int entry_text_ok(const char *name, const char *description, const char *publisher) {
    return file_name_ok(name) && text_ok(description, 240, 1) && text_ok(publisher, 79, 0);
}

static void encode(unsigned char row[ROW], VaultEntry *e, char kind) {
    memset(row, 0, ROW);
    row[0] = (unsigned char)kind;
    record_put32(row + 4, e->id);
    record_put32(row + 8, e->size);
    record_put64(row + 12, e->created);
    memcpy(row + 20, e->sha256, 32);
    record_put32(row + 52, (uint32_t)strlen(e->name));
    record_put32(row + 56, (uint32_t)strlen(e->description));
    memcpy(row + 60, e->name, strlen(e->name));
    memcpy(row + 188, e->description, strlen(e->description));
    memcpy(row + 444, e->publisher, strlen(e->publisher));
    record_put32(row + 524, (uint32_t)strlen(e->publisher));
    if (kind == 'a' || kind == 'r') {
        record_put32(row + 528, (uint32_t)strlen(e->category));
        memcpy(row + 532, e->category, strlen(e->category));
    }
}
static int decode(unsigned char row[ROW], VaultEntry *e) {
    unsigned char hash[32], canonical[ROW];
    uint32_t n = record_get32(row + 52), d = record_get32(row + 56), p = record_get32(row + 524);
    if (n > 100 || d > 240 || p > 79 || !digest(row, 608, hash) || memcmp(hash, row + 608, 32))
        return 0;
    memset(e, 0, sizeof(*e));
    e->id = record_get32(row + 4);
    e->size = record_get32(row + 8);
    e->created = record_get64(row + 12);
    memcpy(e->sha256, row + 20, 32);
    memcpy(e->name, row + 60, n);
    memcpy(e->description, row + 188, d);
    memcpy(e->publisher, row + 444, p);
    if (row[0] == 'a' || row[0] == 'r') {
        uint32_t c = record_get32(row + 528);
        if (c > 48)
            return 0;
        memcpy(e->category, row + 532, c);
        if (!board_path(e->category))
            return 0;
    }
    if (!e->id || e->id > VAULT_ID_MAX || e->size > VAULT_MAX_BYTES ||
        !entry_text_ok(e->name, e->description, e->publisher)) {
        return 0;
    }
    encode(canonical, e, (char)row[0]);
    return !memcmp(row, canonical, 608);
}
static uint64_t timestamp(void) {
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now : 0;
}
static int category_ok(const char *s) {
    return text_ok(s, VAULT_CATEGORY_BYTES, 1) && strcmp(s, "-");
}
static void encode_event(unsigned char row[ROW], const VaultEvent *e) {
    memset(row, 0, ROW);
    row[0] = (unsigned char)e->action;
    record_put32(row + 4, e->file);
    record_put64(row + 8, e->at);
    record_put32(row + 16, (uint32_t)strlen(e->actor));
    record_put32(row + 20, (uint32_t)strlen(e->after));
    memcpy(row + 24, e->actor, strlen(e->actor));
    memcpy(row + 104, e->after, strlen(e->after));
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
static int apply_entry_record(Vault *v, unsigned char row[ROW], VaultEvent *event) {
    VaultEntry entry;
    if (!decode(row, &entry)) {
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
    if (row[0] == 'R' || row[0] == 'r') {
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

/** The same canonical layout is required on input and during journal replay. */
static int parse_board_layout(const char *value, FileBoard *board) {
    unsigned order, keep;
    int used = 0;
    char type[8], canonical[100];
    if (sscanf(value, "%7s %u %u%n", type, &order, &keep, &used) != 3 || value[used] ||
        (strcmp(type, "MENU") && strcmp(type, "BOARD")) || keep > 1000000) {
        return 0;
    }
    snprintf(canonical, sizeof(canonical), "%s %u %u", type, order, keep);
    if (strcmp(canonical, value)) {
        return 0;
    }
    if (board) {
        board->menu = !strcmp(type, "MENU");
        board->order = order;
        board->keep = keep;
    }
    return 1;
}

static int apply_board_policy(Vault *v, const char *policy) {
    FileBoard board = {0};
    int index;
    if (!policy_parse(v, policy, &board, &index)) {
        return 0;
    }
    if (index < 0) {
        index = (int)v->board_count++;
    }
    FileBoard *current = &v->boards[index];
    strcpy(board.display, current->display);
    strcpy(board.info, current->info);
    strcpy(board.sigop, current->sigop);
    strcpy(board.password, current->password);
    board.revision = current->revision;
    board.menu = current->menu;
    board.order = current->order;
    board.keep = current->keep;
    *current = board;
    return 1;
}

/** A guide becomes visible only on k after matching the board, actor and byte count. */
static int apply_guide(Vault *v, const VaultEvent *event) {
    if (event->action == 'i') {
        char *end;
        unsigned long size = strtoul(event->after, &end, 10);
        if (!*event->after || *end || size > 8192) {
            return 0;
        }
        v->info_pending = event->file;
        v->info_length = (unsigned)size;
        v->info_body[0] = 0;
        strcpy(v->info_actor, event->actor);
        return 1;
    }
    if (event->file != v->info_pending || strcmp(v->info_actor, event->actor)) {
        return 0;
    }
    size_t length = strlen(v->info_body);
    size_t n = strlen(event->after);
    if (event->action == 'k') {
        if (n || length != v->info_length || !guide_ok(v->info_body)) {
            return 0;
        }
        strcpy(v->boards[event->file - 1].info, v->info_body);
        v->info_pending = 0;
        return 1;
    }
    if (!n || length + n > v->info_length) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)event->after[i];
        if ((c < 32 && !strchr("\r\n\t", c)) || c == 127) {
            return 0;
        }
    }
    memcpy(v->info_body + length, event->after, n + 1);
    return 1;
}

static int apply_board_event(Vault *v, const VaultEvent *event) {
    FileBoard *board = &v->boards[event->file - 1];
    const char *value = event->after;
    switch (event->action) {
    case 'n':
        if (!text_ok(value, 80, 1)) {
            return 0;
        }
        strcpy(board->display, value);
        return 1;
    case 'o':
        if (!text_ok(value, 79, 1)) {
            return 0;
        }
        strcpy(board->sigop, value);
        return 1;
    case 'p':
        if (*value && (strlen(value) != 97 || value[32] != ' ')) {
            return 0;
        }
        strcpy(board->password, value);
        board->revision = *value ? event->sequence : 0;
        return 1;
    case 'v':
        return parse_board_layout(value, board);
    case 'i':
    case 'j':
    case 'k':
        return apply_guide(v, event);
    default:
        return 0;
    }
}

/** Decode into a zero-initialized event. Re-encoding rejects embedded NULs and stray padding. */
static int decode_event(const unsigned char row[ROW], VaultEvent *event, uint32_t limit) {
    unsigned char sum[32], canonical[ROW];
    uint32_t actor = record_get32(row + 16), value = record_get32(row + 20);
    if (actor > 79 || value > limit || value >= sizeof(event->after) || !digest(row, 608, sum) ||
        memcmp(sum, row + 608, 32)) {
        return 0;
    }
    event->file = record_get32(row + 4);
    event->at = record_get64(row + 8);
    memcpy(event->actor, row + 24, actor);
    memcpy(event->after, row + 104, value);
    if (!text_ok(event->actor, 79, 0)) {
        return 0;
    }
    encode_event(canonical, event);
    return !memcmp(canonical, row, 608);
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
    case 'O':
        strcpy(event->before, entry->publisher);
        strcpy(entry->publisher, value);
        return 1;
    case 'N':
        strcpy(event->before, entry->name);
        strcpy(entry->name, value);
        return 1;
    case 'T':
        if (strcmp(value, "0") && strcmp(value, "1")) {
            return 0;
        }
        entry->ascii = *value == '1';
        return 1;
    case 'E':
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

static int apply_file_event(Vault *v, unsigned char row[ROW], VaultEvent *event) {
    uint32_t limit = VAULT_CATEGORY_BYTES;
    switch (event->action) {
    case 'E':
        limit = 240;
        break;
    case 'O':
        limit = 79;
        break;
    case 'N':
        limit = 100;
        break;
    }
    if (!decode_event(row, event, limit) || !event->file || event->file > v->last) {
        return 0;
    }
    const char *value = event->after;
    if (!(event->action == 'E'   ? text_ok(value, 240, 1)
          : event->action == 'O' ? text_ok(value, 79, 0)
          : event->action == 'N' ? file_name_ok(value)
                                 : category_ok(value))) {
        return 0;
    }
    FileState *file = vault_file(v, event->file);
    if (event->action == 'Q') {
        if ((!file->entry.id && !file->upload.id) || !*value ||
            strlen(value) >= sizeof(file->protocol)) {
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
static int apply_record(Vault *v, unsigned char row[ROW]) {
    unsigned char tag = row[0];
    if (!tag || v->event_count >= VAULT_ID_MAX || (v->info_pending && tag != 'j' && tag != 'k')) {
        return 0;
    }
    VaultEvent event = {0};
    event.action = (char)tag;
    event.sequence = v->event_count + 1;
    int ok;
    if (strchr("ADRar", tag)) {
        ok = apply_entry_record(v, row, &event);
    } else if (tag == 'B') {
        ok = !record_get32(row + 4) && decode_event(row, &event, 240) &&
             apply_board_policy(v, event.after);
    } else if (strchr("noijkpv", tag)) {
        uint32_t id = record_get32(row + 4);
        ok = id && id <= v->board_count && decode_event(row, &event, 240) &&
             apply_board_event(v, &event);
    } else if (strchr("CHPXESFOTNQ", tag)) {
        ok = apply_file_event(v, row, &event);
    } else {
        return 0;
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
    if (!v || v->broken)
        return VAULT_STORAGE;
    char p[4096];
    if (!path(v, p, 0))
        return VAULT_STORAGE;
    int fd = regular_open(p, O_RDWR);
    if (fd < 0)
        return VAULT_STORAGE;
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
    unsigned char header[8], row[ROW];
    if (FSTAT(fd, &st) || st.st_size < 8 || st.st_size > 8 + (int64_t)VAULT_ID_MAX * ROW ||
        (st.st_size - 8) % ROW || st.st_size < v->loaded || !io_all(fd, header, 8, 0) ||
        memcmp(header, "LNVLT001", 8))
        goto fail;
    if (!v->loaded)
        v->loaded = 8;
    if (SEEK(fd, v->loaded, SEEK_SET) < 0)
        goto fail;
    while (v->loaded < st.st_size) {
        if (!io_all(fd, row, ROW, 0) || !apply_record(v, row))
            goto fail;
        v->loaded += ROW;
    }
    if (v->info_pending)
        goto fail;
    *out = fd;
    return VAULT_OK;
fail:
    v->broken = 1;
    CLOSE(fd);
    return VAULT_STORAGE;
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
    unsigned char magic[] = "LNVLT001";
    int ok = io_all(fd, magic, 8, 1) && !SYNC(fd);
    CLOSE(fd);
    if (!ok)
        return VAULT_STORAGE;
    VaultResult r = vault_open(directory, &v);
    if (r == VAULT_OK && !dir_sync(v))
        r = VAULT_STORAGE;
    vault_close(v);
    return r;
}
static int limits(Vault *v) {
    v->file_limit = VAULT_MAX_FILES;
    v->event_limit = VAULT_MAX_EVENTS;
    v->byte_limit = VAULT_TOTAL_BYTES;
    char path[4096];
    snprintf(path, sizeof(path), "%s/limits.conf", v->root);
    int fd = regular_open(path, O_RDONLY);
    if (fd < 0)
        return errno == ENOENT;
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
        if (!*line || *line == '#')
            continue;
        char *value = strchr(line, '=');
        if (!value || !value[1]) {
            ok = 0;
            break;
        }
        *value++ = 0;
        uint64_t n = 0;
        for (char *c = value; *c; c++) {
            if (*c < '0' || *c > '9' || n > (UINT64_MAX - (unsigned)(*c - '0')) / 10) {
                ok = 0;
                break;
            }
            n = n * 10 + (unsigned)(*c - '0');
        }
        unsigned bit = !strcmp(line, "max_files")    ? 1
                       : !strcmp(line, "max_bytes")  ? 2
                       : !strcmp(line, "max_events") ? 4
                                                     : 0;
        if (!ok || !bit || (seen & bit) || (bit != 2 && n > VAULT_ID_MAX)) {
            ok = 0;
            break;
        }
        seen |= bit;
        if (bit == 1)
            v->file_limit = n ? (uint32_t)n : VAULT_ID_MAX;
        else if (bit == 4)
            v->event_limit = n ? (uint32_t)n : VAULT_ID_MAX;
        else
            v->byte_limit = n ? n : UINT64_MAX;
    }
    if (ferror(f))
        ok = 0;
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
    if (!limits(v)) {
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
static VaultResult write_record(Vault *v, int fd, unsigned char row[ROW]) {
    if (!authorized(v))
        return VAULT_DENIED;
    unsigned reserved = v->active_uploads;
    if (row[0] == 'P' || row[0] == 'X') {
        if (reserved)
            reserved--;
    } else if (row[0] == 'R' || row[0] == 'r')
        reserved++;
    if ((uint64_t)v->event_count + 1 + reserved > v->event_limit)
        return VAULT_LIMIT;
    if (!digest(row, 608, row + 608) || SEEK(fd, 0, SEEK_END) < 0 || !io_all(fd, row, ROW, 1) ||
        SYNC(fd) || !apply_record(v, row)) {
        v->broken = 1;
        return VAULT_STORAGE;
    }
    v->loaded += ROW;
    return VAULT_OK;
}

/** Append one validated event under the caller's index lock.
 * Live and offline callers supply different actors and timestamps. Both paths
 * use write_record for authorization, space reservation, sync and replay.
 */
static VaultResult write_event(Vault *v, int fd, char kind, uint32_t id, const char *actor,
                               const char *text, uint64_t at) {
    VaultEvent e = {0};
    e.action = kind;
    e.file = id;
    e.at = at;
    snprintf(e.actor, sizeof(e.actor), "%s", actor);
    snprintf(e.after, sizeof(e.after), "%s", text);
    unsigned char row[ROW];
    encode_event(row, &e);
    return write_record(v, fd, row);
}

VaultResult vault_board_check(Vault *v, const Principal *p, const char *category) {
    if (!allowed(p, CAP_VAULT_UPLOAD) || !allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!board_path(category))
        return VAULT_INVALID;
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
    strcpy(out->name, board->name);
    strcpy(out->read, board->read);
    strcpy(out->upload, board->upload);
    strcpy(out->display, board->display);
}

VaultResult vault_board_get(Vault *v, const Principal *p, const char *name, VaultBoard *out) {
    if (!allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!board_path(name))
        return VAULT_INVALID;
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
            r = !v->board_count || board_manage(v, p, name) ? VAULT_NOT_FOUND : VAULT_DENIED;
        }
    } else if (!board_allows_at(v, p, (unsigned)i, 0)) {
        r = VAULT_DENIED;
    } else {
        board_summary(&v->boards[i], out);
        strcpy(out->info, v->boards[i].info);
        strcpy(out->sigop, v->boards[i].sigop);
        out->can_manage = board_manage(v, p, name);
        out->menu = v->boards[i].menu;
        out->order = v->boards[i].order;
        out->keep = v->boards[i].keep;
        out->locked = v->boards[i].revision != 0;
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_board_set(Vault *v, const Principal *p, const char *name, const char *read,
                            const char *upload) {
    if (!allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!board_path(name) || strlen(read) > 64 || strlen(upload) > 64)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    VaultEvent e = {0};
    e.action = 'B';
    e.at = timestamp();
    strcpy(e.actor, p->subject);
    snprintf(e.after, sizeof(e.after), "%s|%s|%s", *name ? name : "-", read, upload);
    FileBoard b = {0};
    int index;
    if (!board_manage(v, p, name))
        r = VAULT_DENIED;
    else if (!policy_parse(v, e.after, &b, &index))
        r = VAULT_INVALID;
    else if (index < 0 || strcmp(v->boards[index].read, read) ||
             strcmp(v->boards[index].upload, upload)) {
        unsigned char row[ROW];
        encode_event(row, &e);
        r = write_record(v, fd, row);
    }
    CLOSE(fd);
    return r;
}
/* Stable insertion in catalog order keeps equal priorities in registration order. */
static void board_order(const Vault *v, unsigned order[FILE_BOARDS]) {
    for (unsigned i = 0; i < v->board_count; i++) {
        unsigned j = i;
        while (j && v->boards[order[j - 1]].order > v->boards[i].order) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
}

VaultResult vault_boards(Vault *v, const Principal *p, uint32_t cursor, VaultBoard out[8],
                         size_t *count, uint32_t *next) {
    *count = 0;
    *next = 0;
    if (!allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (cursor > FILE_BOARDS)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (!v->board_count) {
        if (!cursor) {
            memset(out, 0, sizeof(*out));
            board_summary(NULL, out);
            out->can_upload = allowed(p, CAP_VAULT_UPLOAD);
            *count = 1;
        }
    } else {
        unsigned order[FILE_BOARDS];
        board_order(v, order);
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
static VaultResult append(Vault *v, int fd, VaultEntry *e, char kind) {
    unsigned char row[ROW];
    encode(row, e, kind);
    return write_record(v, fd, row);
}
/** Under the index lock, resolve one entry for a reader with CAP_VAULT_READ.
 * Returns NULL for missing and inaccessible files alike. The borrowed entry
 * must not outlive the next file cache lookup or the lock.
 */
static const VaultEntry *visible_entry(Vault *v, const Principal *p, uint32_t id) {
    if (!id || id > v->last) {
        return NULL;
    }
    const FileState *file = vault_file(v, id);
    if (!file->entry.id || file->hidden || !board_allows(v, p, file->entry.category, 0)) {
        return NULL;
    }
    return &file->entry;
}

enum { VAULT_PAGE_ENTRIES = 8, VAULT_SCAN_IDS = 256 };

/* A page can be empty and still have a continuation. Count every ID
 * against the scan budget, but only copy visible matches under the lock.
 */
static VaultResult file_page(Vault *v, const Principal *p, uint32_t cursor,
                             const VaultFilter *filter, VaultEntry out[VAULT_PAGE_ENTRIES],
                             size_t *count, uint32_t *next) {
    *count = 0;
    *next = 0;
    if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (cursor > VAULT_ID_MAX) {
        return VAULT_INVALID;
    }
    if (filter->kind == VAULT_FILTER_SEARCH &&
        (!filter->query || !text_ok(filter->query, 80, 1) ||
         (filter->category && !category_ok(filter->category)))) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult result = begin(v, &fd);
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

VaultResult vault_restore(Vault *v, const Principal *p, uint32_t id) {
    if (!allowed(p, CAP_VAULT_MANAGE) && !allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!id || id > VAULT_ID_MAX)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (id > v->last || !(*vault_file(v, id)).entry.id || (*vault_file(v, id)).deleted)
        r = VAULT_NOT_FOUND;
    else if (!board_manage(v, p, (*vault_file(v, id)).entry.category))
        r = VAULT_DENIED;
    else if ((*vault_file(v, id)).hidden) {
        char file[4096];
        path(v, file, id);
        int blob = regular_open(file, O_RDONLY);
        struct STAT st;
        unsigned char value[32];
        uint32_t size = vault_file(v, id)->entry.size;
        int okay = blob >= 0 && !FSTAT(blob, &st) && st.st_size == size &&
                   payload_digest(v, PAYLOAD_RESTORE, blob, -1, size, value) &&
                   !memcmp(value, vault_file(v, id)->entry.sha256, sizeof(value));
        if (blob >= 0)
            CLOSE(blob);
        if (!okay)
            r = VAULT_STORAGE;
        else {
            r = write_event(v, fd, 'S', id, p->subject, "", timestamp());
        }
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_list(Vault *v, const Principal *p, uint32_t cursor, VaultEntry out[8],
                       size_t *count, uint32_t *next) {
    return vault_search(v, p, cursor, "", NULL, out, count, next);
}
/** Only the first visible file represents a category, even on a later page.
 * The caller owns name so looking up another file cannot invalidate it.
 */
static unsigned category_size(Vault *v, const Principal *p, uint32_t id, const char *name) {
    unsigned count = 0;
    for (uint32_t i = 1; i <= v->last; i++) {
        const VaultEntry *entry = visible_entry(v, p, i);
        if (entry && !strcmp(name, entry->category)) {
            if (i < id) {
                return 0;
            }
            count++;
        }
    }
    return count;
}

VaultResult vault_categories(Vault *v, const Principal *p, uint32_t cursor, VaultCategory out[8],
                             size_t *count, uint32_t *next) {
    *count = 0;
    *next = 0;
    if (!allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (cursor > VAULT_ID_MAX)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    uint32_t id = cursor ? cursor : 1;
    unsigned scanned = 0;
    for (; id <= v->last && *count < 8 && scanned < 256; id++, scanned++) {
        const VaultEntry *entry = visible_entry(v, p, id);
        if (!entry) {
            continue;
        }
        char name[VAULT_CATEGORY_BYTES + 1];
        strcpy(name, entry->category);
        unsigned size = category_size(v, p, id, name);
        if (size) {
            strcpy(out[*count].name, name);
            out[(*count)++].count = size;
        }
    }
    *next = id <= v->last ? id : 0;
    CLOSE(fd);
    return VAULT_OK;
}
VaultResult vault_audit(Vault *v, const Principal *p, uint32_t cursor, VaultEvent out[4],
                        size_t *count, uint32_t *next) {
    *count = 0;
    *next = 0;
    if (!allowed(p, CAP_VAULT_MANAGE))
        return VAULT_DENIED;
    if (cursor > VAULT_ID_MAX)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    uint32_t index = cursor ? cursor - 1 : 0;
    for (; index < v->event_count && *count < 4; index++)
        out[(*count)++] = (*vault_event(v, index));
    *next = index < v->event_count ? index + 1 : 0;
    CLOSE(fd);
    return VAULT_OK;
}
static VaultResult change(Vault *v, const Principal *p, uint32_t id, const char *category) {
    if (!allowed(p, CAP_VAULT_MANAGE) && !allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!id || id > VAULT_ID_MAX || (category && !category_ok(category)))
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (category && v->board_count && board_index(v, category) < 0)
        r = VAULT_INVALID;
    else if (id > v->last || !(*vault_file(v, id)).entry.id ||
             (category && (*vault_file(v, id)).hidden))
        r = VAULT_NOT_FOUND;
    else if (!board_manage(v, p, (*vault_file(v, id)).entry.category) ||
             (category && !board_manage(v, p, category)))
        r = VAULT_DENIED;
    else if (category ? strcmp(category, (*vault_file(v, id)).entry.category) != 0
                      : !(*vault_file(v, id)).hidden) {
        r = write_event(v, fd, category ? 'C' : 'H', id, p->subject, category ? category : "",
                        timestamp());
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_category(Vault *v, const Principal *p, uint32_t id, const char *category) {
    return category ? change(v, p, id, category) : VAULT_INVALID;
}
VaultResult vault_info(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    if (!allowed(p, CAP_VAULT_READ)) {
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
    const VaultEntry *entry = visible_entry(v, p, id);
    if (!entry) {
        r = VAULT_NOT_FOUND;
    } else {
        char file[4096];
        path(v, file, id);
        int blob = regular_open(file, O_RDONLY);
        struct STAT st;
        if (blob < 0 || FSTAT(blob, &st) || st.st_size != entry->size) {
            r = VAULT_STORAGE;
        }
        if (blob >= 0) {
            CLOSE(blob);
        }
        if (r == VAULT_OK) {
            *out = *entry;
        }
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_read(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                       unsigned char out[VAULT_CHUNK], size_t *count) {
    return vault_read_block(v, p, id, offset, out, VAULT_CHUNK, count);
}
VaultResult vault_read_block(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                             unsigned char *out, size_t limit, size_t *count) {
    *count = 0;
    if (!out || !limit || limit > VAULT_BLOCK)
        return VAULT_INVALID;
    if (!allowed(p, CAP_VAULT_READ))
        return VAULT_DENIED;
    if (!id || id > VAULT_ID_MAX)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    const VaultEntry *entry = visible_entry(v, p, id);
    if (!entry) {
        CLOSE(fd);
        return VAULT_NOT_FOUND;
    }
    uint32_t size = entry->size;
    if (offset > size) {
        CLOSE(fd);
        return VAULT_INVALID;
    }
    char file[4096];
    path(v, file, id);
    int blob = regular_open(file, O_RDONLY);
    struct STAT st;
    if (blob < 0 || FSTAT(blob, &st) || st.st_size != size || SEEK(blob, offset, SEEK_SET) < 0)
        r = VAULT_STORAGE;
    else {
        size_t n = size - offset;
        if (n > limit)
            n = limit;
        if (!io_all(blob, out, n, 0))
            r = VAULT_STORAGE;
        else
            *count = n;
    }
    if (blob >= 0)
        CLOSE(blob);
    CLOSE(fd);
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
static VaultResult count_reserved_bytes(Vault *v, uint64_t *total) {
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
        if (b < 0 || t < 0) {
            return VAULT_STORAGE;
        }
        uint64_t used = bin + part;
        if (used < reserved) {
            uint64_t remaining = reserved - used;
            if (*total > UINT64_MAX - remaining) {
                return VAULT_STORAGE;
            }
            *total += remaining;
        }
    }
    return VAULT_OK;
}

static VaultResult capacity(Vault *v, uint32_t size, uint32_t *id) {
    uint64_t total = 0;
    uint32_t highest = v->last;
    DIR *dir = opendir(v->root);
    if (!dir)
        return VAULT_STORAGE;
    struct dirent *de;
    VaultResult result = VAULT_OK;
    while ((de = readdir(dir)) != NULL) {
        unsigned number = 0;
        char ext[8], canonical[40];
        int used = 0;
        if (sscanf(de->d_name, "%u.%7s%n", &number, ext, &used) != 2 || de->d_name[used] ||
            (strcmp(ext, "bin") && strcmp(ext, "part")))
            continue;
        snprintf(canonical, sizeof(canonical), "%08u.%s", number, ext);
        if (strcmp(canonical, de->d_name))
            continue;
        char file[4096];
        uint64_t bytes = 0;
        snprintf(file, sizeof(file), "%s/%s", v->root, canonical);
        if (!number || number > VAULT_ID_MAX || file_size(file, &bytes) != 1 ||
            total > UINT64_MAX - bytes) {
            result = VAULT_STORAGE;
            break;
        }
        total += bytes;
        if (number > highest)
            highest = number;
    }
    closedir(dir);
    if (result == VAULT_OK) {
        result = count_reserved_bytes(v, &total);
    }
    if (result != VAULT_OK) {
        return result;
    }
    if (highest >= v->file_limit || total > v->byte_limit || size > v->byte_limit - total)
        return VAULT_LIMIT;
    *id = highest + 1;
    return VAULT_OK;
}

/* Both callers validate the category path before copying into a fresh entry.
 * Only capacity() assigns the ID, under the vault lock. */
static int prepare_entry(VaultEntry *entry, const Principal *p, const char *name,
                         const char *description, const char *category) {
    if (!entry_text_ok(name, description, p->subject)) {
        return 0;
    }
    strcpy(entry->category, category);
    strcpy(entry->name, name);
    strcpy(entry->description, description);
    strcpy(entry->publisher, p->subject);
    return 1;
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
    if (!board_path(category) || !prepare_entry(&e, p, name, description, category)) {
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
    if ((uint64_t)v->event_count + v->active_uploads >= v->event_limit) {
        CLOSE(fd);
        CLOSE(source_fd);
        return VAULT_LIMIT;
    }
    char file[4096];
    r = capacity(v, (uint32_t)source_stat.st_size, &e.id);
    if (r != VAULT_OK)
        goto done;
    e.size = (uint32_t)source_stat.st_size;
    e.created = timestamp();
    path(v, file, e.id);
    int blob = regular_open(file, O_WRONLY | O_CREAT | O_EXCL);
    if (blob < 0) {
        r = VAULT_STORAGE;
        goto done;
    }
    int ok = payload_digest(v, PAYLOAD_IMPORT, source_fd, blob, e.size, e.sha256) && !SYNC(blob);
    CLOSE(blob);
    if (!ok || !dir_sync(v)) {
        r = VAULT_STORAGE;
        goto done;
    }
    r = append(v, fd, &e, *category ? 'a' : 'A');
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
    if (!board_path(category) || !hash || !prepare_entry(&e, p, name, description, category)) {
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
    if (v->active_uploads >= VAULT_UPLOADS || own >= VAULT_UPLOADS_PER_SUBJECT ||
        (uint64_t)v->event_count + v->active_uploads + 2 > v->event_limit)
        r = VAULT_LIMIT;
    else if ((r = capacity(v, size, &e.id)) == VAULT_OK) {
        e.created = timestamp();
        r = append(v, fd, &e, *category ? 'r' : 'R');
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

static VaultResult received(Vault *v, uint32_t id, uint32_t reserved, uint32_t *size) {
    char file[4096];
    uint64_t n = 0;
    path(v, file, id);
    int exists = file_size(file, &n);
    if (!exists) {
        part_path(v, id, file);
        exists = file_size(file, &n);
    }
    if (exists < 0 || n > reserved) {
        return VAULT_STORAGE;
    }
    *size = (uint32_t)n;
    return VAULT_OK;
}
VaultResult vault_upload_status(Vault *v, const Principal *p, uint32_t id, VaultUpload *out) {
    if (!allowed(p, CAP_VAULT_UPLOAD) && !allowed(p, CAP_VAULT_MANAGE))
        return VAULT_DENIED;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    const FileState *reservation;
    r = upload_access(v, p, id, UPLOAD_OWNER_OR_MANAGER, &reservation);
    if (r == VAULT_OK) {
        memset(out, 0, sizeof(*out));
        out->id = id;
        out->size = reservation->upload.size;
        out->state = reservation->state;
        memcpy(out->sha256, reservation->upload.sha256, sizeof(out->sha256));
        if (out->state == VAULT_UPLOAD_ACTIVE) {
            r = received(v, id, out->size, &out->received);
        } else if (out->state == VAULT_UPLOAD_COMMITTED) {
            out->received = out->size;
        }
    }
    CLOSE(fd);
    return r;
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
    char file[4096];
    uint64_t n = 0;
    path(v, file, id);
    int staged = file_size(file, &n);
    if (staged) {
        return staged < 0 ? VAULT_STORAGE : VAULT_INVALID;
    }
    part_path(v, id, file);
    int blob = regular_open(file, O_RDWR);
    if (blob < 0 && errno == ENOENT) {
        blob = regular_open(file, O_RDWR | O_CREAT | O_EXCL);
    }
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
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    const FileState *reservation;
    r = upload_access(v, p, id, UPLOAD_OWNER, &reservation);
    UploadPart part;
    if (r == VAULT_OK) {
        uint32_t reserved = reservation->upload.size;
        if (reservation->state != VAULT_UPLOAD_ACTIVE || offset > reserved ||
            count > reserved - offset) {
            r = VAULT_INVALID;
        } else {
            r = open_upload_part(v, id, reserved, &part);
        }
    }
    if (r == VAULT_OK) {
        r = write_upload_suffix(v, part, offset, bytes, count, out);
        CLOSE(part.fd);
    }
    CLOSE(fd);
    return r;
}
/* Unlink only internally numbered, regular unpublished files under the lock. */
static int remove_staged(const char *file) {
    uint64_t size;
    int exists = file_size(file, &size);
    return exists == 0 || (exists == 1 && !remove(file));
}
VaultResult vault_reclaim(Vault *v, const Principal *p, uint32_t id) {
    if (!allowed(p, CAP_VAULT_UPLOAD) && !allowed(p, CAP_VAULT_MANAGE))
        return VAULT_DENIED;
    if (!id || id > VAULT_ID_MAX)
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (id > v->last) {
        CLOSE(fd);
        return VAULT_NOT_FOUND;
    }
    VaultEntry *e = &(*vault_file(v, id)).entry;
    if (!e->id)
        r = VAULT_NOT_FOUND;
    else if (!board_manage(v, p, e->category) &&
             (!allowed(p, CAP_VAULT_READ) || strcmp(e->publisher, p->subject) ||
              !board_allows(v, p, e->category, 0) || !board_allows(v, p, e->category, 1)))
        r = VAULT_DENIED;
    else {
        if (!(*vault_file(v, id)).deleted) {
            r = write_event(v, fd, 'F', id, p->subject, "", timestamp());
        }
        if (r == VAULT_OK) {
            char file[4096];
            path(v, file, id);
            if (!remove_staged(file) || !dir_sync(v))
                r = VAULT_STORAGE;
        }
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_upload_cancel(Vault *v, const Principal *p, uint32_t id) {
    if (!allowed(p, CAP_VAULT_UPLOAD) && !allowed(p, CAP_VAULT_MANAGE))
        return VAULT_DENIED;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    const FileState *reservation;
    r = upload_access(v, p, id, UPLOAD_OWNER_OR_MANAGER, &reservation);
    if (r == VAULT_OK && reservation->state == VAULT_UPLOAD_COMMITTED) {
        r = VAULT_INVALID;
    } else if (r == VAULT_OK && reservation->state == VAULT_UPLOAD_ACTIVE) {
        char file[4096];
        part_path(v, id, file);
        int ok = remove_staged(file);
        path(v, file, id);
        if (!ok || !remove_staged(file) || !dir_sync(v))
            r = VAULT_STORAGE;
        else
            r = write_event(v, fd, 'X', id, p->subject, "", timestamp());
    }
    CLOSE(fd);
    return r;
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
    unsigned char sum[32];
    if (!payload_digest(v, PAYLOAD_UPLOAD, blob, -1, upload->size, sum)) {
        return VAULT_STORAGE;
    }
    if (memcmp(sum, upload->sha256, sizeof(sum))) {
        return VAULT_INVALID;
    }
    return SYNC(blob) ? VAULT_STORAGE : VAULT_OK;
}

/** Under the index lock, stage verified data without publishing it in the index.
 * A retry may find the numbered file already linked. Verify it again and never
 * replace it. Keep the two directory syncs on either side of part removal.
 */
static VaultResult stage_upload(Vault *v, uint32_t id, const VaultEntry *upload) {
    char file[4096], part[4096];
    path(v, file, id);
    part_path(v, id, part);
    uint64_t size = 0;
    int staged = file_size(file, &size);
    if (staged < 0) {
        return VAULT_STORAGE;
    }
    int blob = regular_open(staged ? file : part, O_RDWR);
    if (blob < 0 && errno == ENOENT && !staged && !upload->size) {
        blob = regular_open(part, O_RDWR | O_CREAT | O_EXCL);
    }
    if (blob < 0) {
        return VAULT_STORAGE;
    }
    VaultResult r = verify_upload(v, blob, upload);
    CLOSE(blob);
    if (r != VAULT_OK) {
        return r;
    }
    if (!staged) {
#ifdef _WIN32
        if (!CreateHardLinkA(file, part, NULL)) {
            return VAULT_STORAGE;
        }
#else
        if (link(part, file)) {
            return VAULT_STORAGE;
        }
#endif
    }
    if (!dir_sync(v) || !remove_staged(part) || !dir_sync(v)) {
        return VAULT_STORAGE;
    }
    return VAULT_OK;
}

VaultResult vault_upload_finish(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    if (!allowed(p, CAP_VAULT_UPLOAD)) {
        return VAULT_DENIED;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    const FileState *reservation;
    r = upload_access(v, p, id, UPLOAD_OWNER, &reservation);
    if (r == VAULT_OK) {
        if (reservation->state == VAULT_UPLOAD_ACTIVE) {
            VaultEntry upload = reservation->upload;
            r = stage_upload(v, id, &upload);
            if (r == VAULT_OK) {
                r = write_event(v, fd, 'P', id, p->subject, "", timestamp());
            }
        } else if (reservation->state != VAULT_UPLOAD_COMMITTED) {
            r = VAULT_INVALID;
        }
    }
    if (r == VAULT_OK) {
        *out = vault_file(v, id)->entry;
    }
    CLOSE(fd);
    return r;
}

/* Values are the existing single-byte journal actions. */
typedef enum {
    VAULT_EDIT_DESCRIPTION = 'E',
    VAULT_EDIT_NAME = 'N',
    VAULT_EDIT_OWNER = 'O',
    VAULT_EDIT_ASCII = 'T'
} FileProperty;

static int property_value_valid(FileProperty kind, const char *value) {
    if (!value) {
        return 0;
    }
    switch (kind) {
    case VAULT_EDIT_DESCRIPTION:
        return text_ok(value, 240, 1);
    case VAULT_EDIT_NAME:
        return file_name_ok(value);
    case VAULT_EDIT_OWNER:
        return text_ok(value, 79, 0);
    case VAULT_EDIT_ASCII:
        return !strcmp(value, "0") || !strcmp(value, "1");
    }
    return 0;
}

/* File ownership never authorizes a rename or ownership transfer. The
 * description checks both board permissions; the ASCII flag checks upload.
 */
static int can_edit_property(Vault *v, const Principal *p, const VaultEntry *entry,
                             FileProperty kind) {
    if (board_manage(v, p, entry->category)) {
        return 1;
    }
    if (kind != VAULT_EDIT_DESCRIPTION && kind != VAULT_EDIT_ASCII) {
        return 0;
    }
    return !strcmp(entry->publisher, p->subject) &&
           (kind != VAULT_EDIT_DESCRIPTION || board_allows(v, p, entry->category, 0)) &&
           board_allows(v, p, entry->category, 1);
}

static VaultResult file_property(Vault *v, const Principal *p, uint32_t id, FileProperty kind,
                                 const char *value) {
    if (kind == VAULT_EDIT_DESCRIPTION) {
        if (!allowed(p, CAP_VAULT_MANAGE) && !allowed(p, CAP_VAULT_UPLOAD | CAP_VAULT_READ)) {
            return VAULT_DENIED;
        }
    } else if (!allowed(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!id || id > VAULT_ID_MAX || !property_value_valid(kind, value)) {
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
    const FileState *file = id <= v->last ? vault_file(v, id) : NULL;
    if (!file || !file->entry.id || file->deleted) {
        result = VAULT_NOT_FOUND;
    } else if (!can_edit_property(v, p, &file->entry, kind)) {
        result = VAULT_DENIED;
    } else if (kind != VAULT_EDIT_DESCRIPTION || strcmp(file->entry.description, value)) {
        result = write_event(v, fd, (char)kind, id, p->subject, value, timestamp());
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
    for (uint32_t i = 1; i <= v->last; i++) {
        const FileState *file = vault_file(v, i);
        if (!file->deleted &&
            ((file->entry.id && !strcmp(file->entry.category, name)) ||
             (file->state == VAULT_UPLOAD_ACTIVE && !strcmp(file->upload.category, name)))) {
            return 1;
        }
    }
    return 0;
}

/** Check request syntax before opening the index, including the canonical MENU/BOARD form. */
static int metadata_valid(char kind, const char *value) {
    switch (kind) {
    case 'i':
        return guide_ok(value);
    case 'n':
        return text_ok(value, 80, 1);
    case 'o':
        return text_ok(value, 79, 1);
    case 'p':
        return text_ok(value, 97, 1);
    case 'v':
        return parse_board_layout(value, NULL) && text_ok(value, 100, 1);
    default:
        return 0;
    }
}

typedef enum { GUIDE_LIVE, GUIDE_SNAPSHOT } GuideFormat;

/** Preserve the two historical fragment boundaries. Live edits avoid splitting
 * a UTF-8 character. Offline copies use fixed 236-byte fragments, validated
 * together on replay. The input is a previously validated complete guide.
 */
static size_t guide_fragment(const char *value, size_t remaining, GuideFormat format) {
    if (format == GUIDE_SNAPSHOT) {
        return remaining > 236 ? 236 : remaining;
    }
    if (remaining <= 240) {
        return remaining;
    }
    size_t size = 240;
    while (size && ((unsigned char)value[size] & 0xc0) == 0x80) {
        size--;
    }
    return size;
}

/** Write the length, fragments and commit in order under one lock and timestamp.
 * The caller handles a failed partial write. No further events may follow it.
 */
static VaultResult write_guide(Vault *v, int fd, uint32_t id, const char *actor, const char *value,
                               uint64_t at, GuideFormat format) {
    size_t length = strlen(value);
    char text[241];
    snprintf(text, sizeof(text), "%zu", length);
    VaultResult r = write_event(v, fd, 'i', id, actor, text, at);
    for (size_t pos = 0; r == VAULT_OK && pos < length;) {
        size_t size = guide_fragment(value + pos, length - pos, format);
        if (!size) {
            return VAULT_STORAGE;
        }
        memcpy(text, value + pos, size);
        text[size] = 0;
        r = write_event(v, fd, 'j', id, actor, text, at);
        pos += size;
    }
    return r == VAULT_OK ? write_event(v, fd, 'k', id, actor, "", at) : r;
}

/** Recheck delegation against the loaded index. A delegated SIGOP change
 * goes through the per-record quota and authorization checks directly.
 */
static VaultResult set_metadata_locked(Vault *v, int fd, const Principal *p, const char *name,
                                       char kind, const char *value) {
    int index = board_index(v, name);
    if (index < 0) {
        return VAULT_NOT_FOUND;
    }
    if (!board_manage(v, p, name)) {
        return VAULT_DENIED;
    }
    uint32_t id = (uint32_t)index + 1;
    if (kind == 'o' && !allowed(p, CAP_VAULT_MANAGE)) {
        if (!sigop_grant(v, p, name, 1)) {
            return VAULT_DENIED;
        }
        return write_event(v, fd, kind, id, p->subject, value, timestamp());
    }
    if (kind == 'v' && !strncmp(value, "MENU ", 5) && vault_board_has_files(v, name)) {
        return VAULT_INVALID;
    }
    /* Conservatively reserve space for complete fragments plus length and commit. */
    size_t needed = kind == 'i' ? 2 + (strlen(value) + 235) / 236 : 1;
    if ((uint64_t)v->event_count + v->active_uploads + needed > v->event_limit) {
        return VAULT_LIMIT;
    }
    if (kind != 'i') {
        return write_event(v, fd, kind, id, p->subject, value, timestamp());
    }
    VaultResult r = write_guide(v, fd, id, p->subject, value, timestamp(), GUIDE_LIVE);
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
    if (!board_path(name) || !metadata_valid(kind, value)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = begin(v, &fd);
    if (r == VAULT_OK) {
        r = set_metadata_locked(v, fd, p, name, kind, value);
        CLOSE(fd);
    }
    return r;
}

/** Emit a board before any child so replay can resolve its parent. */
static VaultResult snapshot_board(Vault *copy, int out, uint32_t id, const FileBoard *board) {
    char text[241];
    snprintf(text, sizeof(text), "%s|%s|%s", *board->name ? board->name : "-", board->read,
             board->upload);
    VaultResult r = write_event(copy, out, 'B', 0, "snapshot", text, 0);
    if (r == VAULT_OK && *board->display) {
        r = write_event(copy, out, 'n', id, "snapshot", board->display, 0);
    }
    if (r == VAULT_OK && *board->sigop) {
        r = write_event(copy, out, 'o', id, "snapshot", board->sigop, 0);
    }
    if (r == VAULT_OK && *board->password) {
        r = write_event(copy, out, 'p', id, "snapshot", board->password, 0);
    }
    if (r == VAULT_OK) {
        snprintf(text, sizeof(text), "%s %u %u", board->menu ? "MENU" : "BOARD", board->order,
                 board->keep);
        r = write_event(copy, out, 'v', id, "snapshot", text, 0);
    }
    if (r == VAULT_OK && *board->info) {
        r = write_guide(copy, out, id, "snapshot", board->info, 0, GUIDE_SNAPSHOT);
    }
    return r;
}

/** Recreate the original reservation before its outcome. The commit belongs
 * to the uploader, even if the file now has a different owner. Only the
 * separate destination index may be updated while file is borrowed.
 */
static VaultResult snapshot_file(Vault *copy, int out, uint32_t id, const FileState *file) {
    if (!file->entry.id && !file->upload.id) {
        return VAULT_OK;
    }
    VaultEntry entry = file->entry;
    char tag = *entry.category ? 'a' : 'A';
    if (file->upload.id) {
        if (file->state != VAULT_UPLOAD_COMMITTED) {
            entry = file->upload;
        }
        strcpy(entry.publisher, file->upload.publisher);
        entry.created = file->upload.created;
        tag = *entry.category ? 'r' : 'R';
    }
    VaultResult r = append(copy, out, &entry, tag);
    if (r == VAULT_OK && *file->protocol) {
        r = write_event(copy, out, 'Q', id, "snapshot", file->protocol, 0);
    }
    if (r == VAULT_OK && file->state == VAULT_UPLOAD_COMMITTED) {
        r = write_event(copy, out, 'P', id, file->upload.publisher, "", file->entry.created);
    }
    if (r == VAULT_OK && file->state == VAULT_UPLOAD_CANCELLED) {
        r = write_event(copy, out, 'X', id, file->upload.publisher, "", 0);
    }
    if (r != VAULT_OK || !file->entry.id) {
        return r;
    }
    if (strcmp(entry.publisher, file->entry.publisher)) {
        r = write_event(copy, out, 'O', id, "snapshot", file->entry.publisher, 0);
    }
    if (r == VAULT_OK && file->entry.ascii) {
        r = write_event(copy, out, 'T', id, "snapshot", "1", 0);
    }
    if (r == VAULT_OK && (file->deleted || file->hidden)) {
        r = write_event(copy, out, file->deleted ? 'F' : 'H', id, "snapshot", "", 0);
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
    copy->event_limit = copy->file_limit = VAULT_ID_MAX;
    copy->byte_limit = UINT64_MAX;
    if (!io_all(out, (unsigned char *)"LNVLT001", 8, 1)) {
        r = VAULT_STORAGE;
    }
    for (unsigned i = 0; r == VAULT_OK && i < v->board_count; i++) {
        r = snapshot_board(copy, out, i + 1, &v->boards[i]);
    }
    for (uint32_t id = 1; r == VAULT_OK && id <= v->last; id++) {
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

VaultResult vault_password(Vault *v, const Principal *p, const char *name, const char *password) {
    if (!*password)
        return vault_board_metadata(v, p, name, 'p', "");
    size_t n = strlen(password);
    unsigned char salt[16], hash[32];
    char encoded[98];
    if (n < 8 || n > 128)
        return VAULT_INVALID;
    if (RAND_bytes(salt, 16) != 1 ||
        PKCS5_PBKDF2_HMAC(password, (int)n, salt, 16, 600000, EVP_sha256(), 32, hash) != 1)
        return VAULT_STORAGE;
    for (unsigned i = 0; i < 16; i++)
        snprintf(encoded + i * 2, 3, "%02x", salt[i]);
    encoded[32] = ' ';
    for (unsigned i = 0; i < 32; i++)
        snprintf(encoded + 33 + i * 2, 3, "%02x", hash[i]);
    VaultResult result = vault_board_metadata(v, p, name, 'p', encoded);
    OPENSSL_cleanse(hash, sizeof(hash));
    return result;
}
VaultResult vault_unlock(Vault *v, const Principal *p, const char *name, const char *password,
                         uint32_t *id, uint32_t *revision) {
    if (!allowed(p, CAP_VAULT_READ) || strlen(password) > 128)
        return VAULT_DENIED;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    int i = board_index(v, name);
    if (i < 0 || !v->boards[i].revision)
        r = VAULT_NOT_FOUND;
    else {
        unsigned char salt[16], expected[32], hash[32];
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
        if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, 16, 600000, EVP_sha256(), 32,
                              hash) != 1)
            r = VAULT_STORAGE;
        else if (CRYPTO_memcmp(hash, expected, 32))
            r = VAULT_DENIED;
        else {
            *id = (uint32_t)i + 1;
            *revision = b->revision;
        }
        OPENSSL_cleanse(hash, sizeof(hash));
    }
    CLOSE(fd);
    return r;
}

int vault_log_policy(Vault *v, uint32_t file, unsigned *board, unsigned *keep) {
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return 0;
    int i = file <= v->last && (*vault_file(v, file)).entry.id
                ? board_index(v, (*vault_file(v, file)).entry.category)
                : -1;
    *board = i >= 0 ? (unsigned)i + 1 : 0;
    *keep = i >= 0 ? v->boards[i].keep : 0;
    CLOSE(fd);
    return 1;
}

VaultResult vault_copy(Vault *v, const Principal *p, uint32_t id, const char *category,
                       VaultEntry *out) {
    if (!board_path(category))
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    int source = -1, target = -1;
    char src[4096], dst[4096];
    VaultEntry e = {0};
    if (!id || id > v->last || !(*vault_file(v, id)).entry.id || (*vault_file(v, id)).hidden) {
        r = VAULT_NOT_FOUND;
        goto done_copy;
    }
    e = (*vault_file(v, id)).entry;
    if ((v->board_count && board_index(v, category) < 0) || !board_manage(v, p, e.category) ||
        !board_manage(v, p, category) || !board_allows(v, p, category, 1)) {
        r = VAULT_DENIED;
        goto done_copy;
    }
    if (e.size > ln_limit("FILE", VAULT_MAX_BYTES) ||
        (uint64_t)v->event_count + v->active_uploads + 3 > v->event_limit) {
        r = VAULT_LIMIT;
        goto done_copy;
    }
    r = capacity(v, e.size, &e.id);
    if (r != VAULT_OK)
        goto done_copy;
    path(v, src, id);
    path(v, dst, e.id);
    source = regular_open(src, O_RDONLY);
    if (source < 0) {
        r = VAULT_STORAGE;
        goto done_copy;
    }
    target = regular_open(dst, O_WRONLY | O_CREAT | O_EXCL);
    if (target < 0) {
        r = VAULT_STORAGE;
        goto done_copy;
    }
    unsigned char sum[32];
    int ok = payload_digest(v, PAYLOAD_COPY, source, target, e.size, sum) &&
             !memcmp(sum, e.sha256, sizeof(sum)) && !SYNC(target);
    CLOSE(target);
    target = -1;
    if (!ok || !dir_sync(v)) {
        remove(dst);
        r = VAULT_STORAGE;
        goto done_copy;
    }
    strcpy(e.category, category);
    r = append(v, fd, &e, *category ? 'a' : 'A');
    /* Only these outcomes guarantee write_record stopped before writing.
     * The numbered target was created exclusively under the vault lock.
     * Never unlink on an uncertain write or after publication. */
    if (r == VAULT_DENIED || r == VAULT_LIMIT) {
        if (!remove_staged(dst) || !dir_sync(v))
            r = VAULT_STORAGE;
        goto done_copy;
    }
    if (r == VAULT_OK)
        r = write_event(v, fd, 'Q', e.id, p->subject, "COPY", timestamp());
    if (r == VAULT_OK && e.ascii)
        r = write_event(v, fd, 'T', e.id, p->subject, "1", timestamp());
    if (r == VAULT_OK)
        *out = e;
done_copy:
    if (source >= 0)
        CLOSE(source);
    if (target >= 0)
        CLOSE(target);
    CLOSE(fd);
    return r;
}

VaultResult vault_upload_protocol(Vault *v, const Principal *p, uint32_t id, const char *protocol) {
    if (!*protocol || strlen(protocol) > 11 || !category_ok(protocol))
        return VAULT_INVALID;
    int fd;
    VaultResult r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    if (!id || id > v->last)
        r = VAULT_NOT_FOUND;
    else {
        FileState *f = vault_file(v, id);
        if (!f->upload.id || strcmp(f->upload.publisher, p->subject))
            r = VAULT_DENIED;
        else if (strcmp(f->protocol, protocol)) {
            if ((uint64_t)v->event_count + v->active_uploads + 1 > v->event_limit)
                r = VAULT_LIMIT;
            else
                r = write_event(v, fd, 'Q', id, p->subject, protocol, timestamp());
        }
    }
    CLOSE(fd);
    return r;
}
VaultResult vault_protocol(Vault *v, const Principal *p, uint32_t id, char out[12]) {
    VaultEntry entry;
    VaultResult r = vault_info(v, p, id, &entry);
    if (r != VAULT_OK)
        return r;
    int fd;
    r = begin(v, &fd);
    if (r != VAULT_OK)
        return r;
    snprintf(out, 12, "%s", *vault_file(v, id)->protocol ? vault_file(v, id)->protocol : "UNKNOWN");
    CLOSE(fd);
    return r;
}
