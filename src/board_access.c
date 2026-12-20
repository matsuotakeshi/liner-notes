#define _POSIX_C_SOURCE 200809L
#include "board_access.h"
#include "board_index.h"
#include "board_policy.h"
#include "board_policy_repository.h"
#include "board_topology_repository.h"
#include "catalog.h"
#include "members.h"
#include "durable.h"
#include "db_index.h"
#include <openssl/rand.h>
#include <stdlib.h>
#include <string.h>

/* Only the board worker touches these records. The journal is authoritative.
 * The SQLite cache is temporary and is rebuilt in sequence order on open. */
static Durable access_journal = {-1, 0, 0};
static DbIndex accesses_db;
static size_t access_count;
static char access_path[4096];
static int access_changed;
static const char magic[] = "LNBACC01";

static BoardAccessRecord *access_at(size_t index) {
    if (!accesses_db.sql) {
        db_open(&accesses_db, NULL, "", sizeof(BoardAccessRecord));
    }
    return db_at(&accesses_db, index);
}

static int access_load(void *unused, const DurableRow *r) {
    (void)unused;
    /* The journal stores a canonical positive decimal board ID. Reject leading
     * zeroes, signs and out-of-range numbers before narrowing to uint32_t. */
    if ((r->kind != 'R' && r->kind != 'P') || r->actor > MEMBER_MAX || !r->target ||
        r->time > 253402300799ULL || r->text[0] < '1' || r->text[0] > '9') {
        return 0;
    }
    char *end = NULL;
    unsigned long board = strtoul(r->text, &end, 10);
    if (*end || board > CATALOG_MAX || !catalog_known((uint32_t)board)) {
        return 0;
    }
    *access_at(access_count++) =
        (BoardAccessRecord){r->sequence, (uint32_t)board, r->target, r->actor, r->time, r->kind};
    return 1;
}

void board_access_close(void) {
    dj_close(&access_journal);
    db_close(&accesses_db);
    access_count = 0;
    access_changed = 0;
}

int board_access_open(const char *path) {
    int size = snprintf(access_path, sizeof(access_path), "%s.boardaccess", path);
    if (size <= 0 || (size_t)size >= sizeof(access_path) ||
        !dj_open(&access_journal, access_path, magic, access_load, NULL)) {
        board_access_close();
        return 0;
    }
    return 1;
}

int board_access_validate_history(void) {
    for (size_t i = 0; i < access_count; i++) {
        const BoardAccessRecord *row = access_at(i);
        if (!board_index_was_on(row->article, row->board)) {
            return 0;
        }
    }
    return 1;
}

int board_access_broken(void) {
    return access_journal.broken;
}

static size_t select_retained(unsigned char *retain) {
    uint32_t counts[CATALOG_MAX + 1] = {0};
    size_t kept = 0;
    for (size_t i = access_count; i > 0; i--) {
        const BoardAccessRecord *a = access_at(i - 1);
        uint32_t keep = policy_deleted(a->board) ? 0 : policy_log_keep(a->board);
        if (counts[a->board] < keep) {
            counts[a->board]++;
            retain[i - 1] = 1;
            kept++;
        }
    }
    return kept;
}

static int open_snapshot(char *temporary, size_t capacity) {
    unsigned char random[8];
    char suffix[17];
    if (RAND_bytes(random, sizeof(random)) != 1) {
        return -1;
    }
    for (unsigned i = 0; i < 8; i++) {
        snprintf(suffix + i * 2, 3, "%02x", random[i]);
    }
    int size = snprintf(temporary, capacity, "%s.retaining-%s", access_path, suffix);
    if (size <= 0 || (size_t)size >= capacity) {
        return -1;
    }
#ifdef _WIN32
    return _open(temporary, _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    return open(temporary, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
#endif
}

static int lock_snapshot(int fd) {
#ifdef _WIN32
    OVERLAPPED ov = {0};
    return LockFileEx((HANDLE)_get_osfhandle(fd),
                      LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov) != 0;
#else
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    return storage_lock(fd, &lock) == 0;
#endif
}

/* Preserve the timestamp, unlike a new event passed to dj_append. */
static int write_record(int fd, uint32_t sequence, const BoardAccessRecord *a) {
    unsigned char row[DJ_ROW] = {0};
    char board[20];
    int n = snprintf(board, sizeof(board), "%u", a->board);
    row[0] = (unsigned char)a->kind;
    dj_put(row + 4, sequence);
    dj_put(row + 8, a->user);
    dj_put(row + 12, a->article);
    dj_put(row + 16, (uint32_t)a->time);
    dj_put(row + 20, (uint32_t)(a->time >> 32));
    dj_put(row + 24, (uint32_t)n);
    memcpy(row + 28, board, (size_t)n);
    dj_put(row + DJ_ROW - 4, dj_sum(row));
    return dj_io(fd, row, DJ_ROW, 1) == DJ_ROW;
}

static int write_snapshot(Durable *next, const unsigned char *retain) {
    unsigned char header[8];
    memcpy(header, magic, sizeof(header));
    if (!lock_snapshot(next->fd) || dj_io(next->fd, header, sizeof(header), 1) != 8) {
        return 0;
    }
    for (size_t i = 0; i < access_count; i++) {
        if (retain[i] && !write_record(next->fd, ++next->sequence, access_at(i))) {
            return 0;
        }
    }
    return DJ_SYNC(next->fd) == 0;
}

#ifndef _WIN32
static int sync_parent(void) {
    char directory[4096];
    strcpy(directory, access_path);
    char *slash = strrchr(directory, '/');
    if (slash) {
        if (slash == directory) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }
    } else {
        strcpy(directory, ".");
    }
    int dir = open(directory, O_RDONLY);
    if (dir < 0) {
        return 0;
    }
    int error = storage_sync(dir);
    storage_close(dir);
    return !error;
}
#endif

/* Takes ownership of the synced snapshot, including on replacement failure. */
static int publish_snapshot(Durable next, const char *temporary, const unsigned char *retain) {
#ifdef _WIN32
    (void)retain;
    /* Windows cannot replace an open CRT target. The main board lock is still held. */
    dj_close(&access_journal);
    dj_close(&next);
    if (!MoveFileExA(temporary, access_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        access_journal.broken = 1;
        return 0;
    }
    /* Reload exactly the new snapshot and reacquire its exclusive lock. */
    access_count = 0;
    access_changed = 1;
    return dj_open(&access_journal, access_path, magic, access_load, NULL);
#else
    if (storage_rename(temporary, access_path)) {
        dj_close(&next);
        return 0;
    }
    dj_close(&access_journal);
    if (storage_database()) {
        uint32_t sequence = next.sequence;
        dj_close(&next);
        next.fd = storage_open(access_path, O_RDWR, 0600);
        next.sequence = sequence;
        if (next.fd < 0) {
            return 0;
        }
    }
    access_journal = next;
    size_t n = 0;
    for (size_t i = 0; i < access_count; i++) {
        if (retain[i]) {
            BoardAccessRecord row = *access_at(i);
            row.sequence = (uint32_t)n + 1;
            *access_at(n++) = row;
        }
    }
    access_count = n;
    access_changed = 1;
    return sync_parent();
#endif
}

/* The board-store lock excludes a second writer during replacement. */
static int access_prune(int force) {
    unsigned char *retain = calloc(access_count ? access_count : 1, 1);
    if (!retain) {
        return 0;
    }
    size_t kept = select_retained(retain);
    if (kept == access_count || (!force && access_count - kept < 64)) {
        free(retain);
        return 1;
    }
    char temporary[4160];
    Durable next = {open_snapshot(temporary, sizeof(temporary)), 0, 0};
    int ok = 0;
    if (next.fd >= 0 && write_snapshot(&next, retain)) {
        ok = publish_snapshot(next, temporary, retain);
    } else {
        /* Leave any failed temporary file for inspection. */
        dj_close(&next);
    }
    free(retain);
    return ok;
}

int board_access_compact(void) {
    return access_prune(1);
}

int board_access_take_refresh(void) {
    int pending = access_changed;
    access_changed = 0;
    return pending;
}

int board_access_record(char kind, uint32_t article, uint32_t user) {
    uint32_t b = board_index_article(article)->board;
    if (!policy_log_keep(b)) {
        return 1;
    }

    DurableRow r = {0};
    r.kind = kind;
    r.target = article;
    r.actor = user;
    snprintf(r.text, sizeof(r.text), "%u", b);
    if (!dj_append(&access_journal, &r) || !access_load(NULL, &r) || !access_prune(0)) {
        access_journal.broken = 1;
        return 0;
    }
    return 1;
}

int board_policy_repository_prune(void) {
    if (board_access_compact()) {
        return 1;
    }
    access_journal.broken = 1;
    return 0;
}

uint32_t board_policy_repository_access_count(void) {
    return (uint32_t)access_count;
}

int board_policy_repository_access_get(uint32_t index, BoardAccessRecord *out) {
    memset(out, 0, sizeof(*out));
    if (board_policy_repository_broken() || index >= access_count) {
        return 0;
    }
    *out = *access_at(index);
    return 1;
}

int board_topology_repository_delete(uint32_t board, uint32_t actor) {
    if (!policy_delete(board, actor) || !board_access_compact()) {
        access_journal.broken = 1;
        return 0;
    }
    return 1;
}
