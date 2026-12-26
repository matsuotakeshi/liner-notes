#define _POSIX_C_SOURCE 200809L
#include "board_access.h"
#include "board_index.h"
#include "board_policy.h"
#include "board_policy_repository.h"
#include "board_topology_repository.h"
#include "catalog.h"
#include "members.h"
#include "durable.h"
#include "journal_lock.h"
#include "journal_number.h"
#include "journal_retention.h"
#include "db_index.h"
#include <stdlib.h>
#include <string.h>

/* Only the board worker touches these records. The journal is authoritative.
 * The SQLite cache is temporary and is rebuilt in sequence order on open. */
static Durable access_journal = {-1, 0, 0};
static DbIndex accesses_db;
static size_t access_count;
/* A board cannot have more rows than the journal's 32-bit sequence. */
static uint32_t board_counts[CATALOG_MAX + 1];
enum { ACCESS_PRUNE_BATCH = 64 };
static char access_path[4096];
static int access_changed;
static const char magic[] = "LNBACC01";

static BoardAccessRecord *access_at(size_t index) {
    if (!accesses_db.sql) {
        db_open(&accesses_db, NULL, "", sizeof(BoardAccessRecord));
    }
    return db_at(&accesses_db, index);
}

/* The counts describe the indexed prefix, independent of the current policy. */
static void reset_access_counts(void) {
    access_count = 0;
    memset(board_counts, 0, sizeof(board_counts));
}

static void index_access(BoardAccessRecord row) {
    *access_at(access_count++) = row;
    board_counts[row.board]++;
}

static int access_load(void *unused, const DurableRow *r) {
    (void)unused;
    const char *cursor = r->text;
    uint32_t board;
    if ((r->kind != 'R' && r->kind != 'P') || r->actor > MEMBER_MAX || !r->target ||
        r->time > 253402300799ULL || !journal_id32(&cursor, CATALOG_MAX, '\0', &board) ||
        !catalog_known(board)) {
        return 0;
    }
    index_access((BoardAccessRecord){r->sequence, board, r->target, r->actor, r->time, r->kind});
    return 1;
}

void board_access_close(void) {
    dj_close(&access_journal);
    db_close(&accesses_db);
    reset_access_counts();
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

/* Read the current limits once per populated board. The threshold applies
 * to the sum of excess rows across all boards, including deleted boards. */
static size_t retention_limits(uint32_t *remaining) {
    size_t excess = 0;
    for (uint32_t board = 1; board <= CATALOG_MAX; board++) {
        uint32_t rows = board_counts[board];
        if (!rows) {
            continue;
        }
        uint32_t keep = policy_deleted(board) ? 0 : policy_log_keep(board);
        remaining[board] = rows < keep ? rows : keep;
        excess += rows - remaining[board];
    }
    return excess;
}

/* Visit the working index only when a replacement is actually due. */
static int select_retained(unsigned char *retain, int force) {
    size_t threshold = force ? 1 : ACCESS_PRUNE_BATCH;
    if (access_count < threshold) {
        return 0;
    }
    uint32_t remaining[CATALOG_MAX + 1] = {0};
    size_t excess = retention_limits(remaining);
    if (excess < threshold) {
        return 0;
    }
    size_t needed = access_count - excess;
    for (size_t i = access_count; i > 0 && needed; i--) {
        uint32_t board = access_at(i - 1)->board;
        if (remaining[board]) {
            remaining[board]--;
            retain[i - 1] = 1;
            needed--;
        }
    }
    return 1;
}

/* Preserve the timestamp, unlike a new event passed to dj_append. */
static int write_record(Durable *next, const BoardAccessRecord *a) {
    char board[20];
    int n = snprintf(board, sizeof(board), "%u", a->board);
    return n > 0 && (size_t)n < sizeof(board) &&
           dj_snapshot(next, a->kind, a->user, a->article, a->time, board);
}

static int write_snapshot(Durable *next, const unsigned char *retain) {
    unsigned char header[8];
    memcpy(header, magic, sizeof(header));
    if (!journal_try_lock(next->fd) || dj_io(next->fd, header, sizeof(header), 1) != 8) {
        return 0;
    }
    for (size_t i = 0; i < access_count; i++) {
        if (retain[i] && !write_record(next, access_at(i))) {
            return 0;
        }
    }
    return DJ_SYNC(next->fd) == 0;
}

/* Takes ownership of the synced snapshot, including on replacement failure. */
static int publish_snapshot(Durable next, const char *temporary, const unsigned char *retain) {
    if (!dj_replace_snapshot(&access_journal, &next, temporary, access_path)) {
        return 0;
    }
#ifdef _WIN32
    (void)retain;
    /* Reload exactly the new snapshot and reacquire its exclusive lock. */
    reset_access_counts();
    access_changed = 1;
    return dj_open(&access_journal, access_path, magic, access_load, NULL);
#else
    if (!dj_adopt_snapshot(&access_journal, &next, access_path)) {
        return 0;
    }
    /* Copy the borrowed row before indexing it. The destination can only
     * equal or precede the source, so unread rows are never overwritten. */
    size_t original = access_count;
    reset_access_counts();
    for (size_t i = 0; i < original; i++) {
        if (retain[i]) {
            BoardAccessRecord row = *access_at(i);
            row.sequence = (uint32_t)access_count + 1;
            index_access(row);
        }
    }
    access_changed = 1;
    return journal_sync_parent(access_path);
#endif
}

/* The board-store lock excludes a second writer during replacement. */
static int access_prune(int force) {
    unsigned char *retain = calloc(access_count ? access_count : 1, 1);
    if (!retain) {
        return 0;
    }
    if (!select_retained(retain, force)) {
        free(retain);
        return 1;
    }
    char temporary[4160];
    int fd = journal_retention_open(access_path, temporary, sizeof(temporary));
    Durable next = {fd, 0, 0};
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

/* Startup only rebuilds the index. Enforce retention on a live append after
 * indexing the new row, even if compaction will replace the open journal. */
static int apply_new_access(void *context, const DurableRow *row) {
    return access_load(context, row) && access_prune(0);
}

int board_access_record(char kind, uint32_t article, uint32_t user) {
    uint32_t board = board_index_article(article)->board;
    if (!policy_log_keep(board)) {
        return 1;
    }

    DurableRow row = {.kind = kind, .target = article, .actor = user};
    snprintf(row.text, sizeof(row.text), "%u", board);
    return dj_append_apply(&access_journal, &row, apply_new_access, NULL);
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
