#include "storage_sqlite.h"
#ifndef DURABLE_H
#define DURABLE_H
#include "record_bytes.h"
/* Independent append journals. Sync before acknowledgement; refuse damaged tails. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "journal_lock.h"
#include "journal_io.h"
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define DJ_OPEN(p) _open(p, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE)
#define DJ_WRITE _write
#define DJ_CLOSE _close
#define DJ_SYNC _commit
#define DJ_SEEK _lseeki64
#else
#include <unistd.h>
#define DJ_OPEN(p) storage_open(p, O_RDWR | O_CREAT | O_NOFOLLOW, 0600)
#define DJ_WRITE storage_write
#define DJ_CLOSE storage_close
#define DJ_SYNC storage_sync
#define DJ_SEEK storage_seek
#endif
#define DJ_TEXT 3000
#define DJ_ROW 4096
#define DJ_TEXT_OFFSET 28
#define DJ_CHECKSUM_OFFSET (DJ_ROW - 4)
typedef struct {
    int fd, broken;
    uint32_t sequence;
} Durable;
typedef struct {
    char kind;
    uint32_t sequence, actor, target;
    uint64_t time;
    char text[DJ_TEXT + 1];
} DurableRow;

/** Synchronous store operation. Borrow the row only for the duration of this call. */
typedef int (*DurableApply)(void *context, const DurableRow *row);

static inline uint32_t dj_sum(const unsigned char *p) {
    return record_fnv1a(p, DJ_CHECKSUM_OFFSET);
}
static inline int dj_io(int fd, unsigned char *p, size_t n, int writing) {
    return writing ? journal_write_bytes(fd, p, n) : journal_read_bytes(fd, p, n);
}
static inline void dj_close(Durable *j) {
    if (j->fd >= 0) {
        DJ_CLOSE(j->fd);
    }
    j->fd = -1;
}

/** Replace a journal with a synchronized snapshot. The caller decides when
 * to sync the parent directory and whether to replay or adopt the replacement.
 * @param live Current journal. On POSIX a failed rename leaves it open.
 * @param next Synced snapshot. Only POSIX success leaves this descriptor open.
 * @param temporary Snapshot path.
 * @param path Live journal path.
 * @return Nonzero after replacement. Windows must close both handles first,
 * so failure there always leaves the journal unusable until reopened.
 */
static inline int dj_replace_snapshot(Durable *live, Durable *next, const char *temporary,
                                      const char *path) {
#ifdef _WIN32
    dj_close(live);
    dj_close(next);
    if (!MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        live->broken = 1;
        return 0;
    }
#else
    if (storage_rename(temporary, path)) {
        dj_close(next);
        return 0;
    }
    dj_close(live);
#endif
    return 1;
}

#ifndef _WIN32
/** Transfer a published snapshot to a store that keeps its working index.
 * @param live Closed journal after successful replacement.
 * @param next Owned snapshot, consumed even on failure.
 * @param path Published journal path.
 * @return Nonzero when live owns the new descriptor and its sequence number.
 * SQLite copied the temporary file into a stream, so reopen that stream.
 * A regular file keeps its descriptor and lock across rename.
 */
static inline int dj_adopt_snapshot(Durable *live, Durable *next, const char *path) {
    if (storage_database()) {
        dj_close(next);
        next->fd = storage_open(path, O_RDWR, 0600);
        if (next->fd < 0) {
            return 0;
        }
    }
    *live = *next;
    next->fd = -1;
    return 1;
}
#endif

/* Caller owns the newly opened descriptor, including on failure. Preserve each
 * store's open policy. Successful preparation leaves the cursor at row one. */
static inline int dj_prepare(int fd, const char *path, const char magic[8]) {
    if (!journal_lock_and_sync_parent(fd, path)) {
        return 0;
    }
    unsigned char header[8];
    int n = dj_io(fd, header, sizeof(header), 0);
    if (n != 0) {
        return n == 8 && !memcmp(header, magic, 8);
    }
    memcpy(header, magic, 8);
    return dj_io(fd, header, sizeof(header), 1) == 8 && !DJ_SYNC(fd);
}
/* A short write or failed sync must poison the owning journal before another append. */
static inline int dj_append_bytes(int fd, unsigned char *row, size_t bytes) {
    return bytes <= DJ_ROW && DJ_SEEK(fd, 0, SEEK_END) >= 0 &&
           dj_io(fd, row, bytes, 1) == (int)bytes && !DJ_SYNC(fd);
}

/** Validate a complete record without changing the journal or its indexes.
 * @param row Borrowed DJ_ROW bytes, including the checksum.
 * @param previous Sequence of the last accepted record, initially zero.
 * @param item Receives a copy with zero-terminated text only on success.
 * @return Nonzero for a well-formed consecutive row. The store validates its meaning.
 */
static inline int dj_decode(const unsigned char row[DJ_ROW], uint32_t previous, DurableRow *item) {
    uint32_t len = record_get32(row + 24);
    if (row[1] || row[2] || row[3] || len > DJ_TEXT || memchr(row + DJ_TEXT_OFFSET, 0, len)) {
        return 0;
    }
    uint32_t sequence = record_get32(row + 4);
    if (dj_sum(row) != record_get32(row + DJ_CHECKSUM_OFFSET) || previous == UINT32_MAX ||
        sequence != previous + 1) {
        return 0;
    }
    for (size_t i = DJ_TEXT_OFFSET + len; i < DJ_CHECKSUM_OFFSET; i++) {
        if (row[i]) {
            return 0;
        }
    }
    memset(item, 0, sizeof(*item));
    item->kind = (char)row[0];
    item->sequence = sequence;
    item->actor = record_get32(row + 8);
    item->target = record_get32(row + 12);
    item->time = record_get64(row + 16);
    memcpy(item->text, row + DJ_TEXT_OFFSET, len);
    return 1;
}

/** Open and replay a journal in order. On failure close the descriptor without
 * truncating the file. The store owns any prefix already accepted by apply.
 * @param j Receives the open journal on success. Close with dj_close.
 * @param path Borrowed journal path.
 * @param magic Expected eight-byte file header.
 * @param apply Receives a borrowed row for one call. NULL requires a header-only file.
 * @param ctx Borrowed store context, possibly NULL.
 * @return Nonzero at clean EOF with all records accepted.
 */
static inline int dj_open(Durable *j, const char *path, const char magic[8], DurableApply apply,
                          void *ctx) {
    j->fd = DJ_OPEN(path);
    j->sequence = 0;
    j->broken = 0;
    if (j->fd < 0) {
        return 0;
    }
#ifndef _WIN32
    struct stat st;
    if (storage_fstat(j->fd, &st) || !S_ISREG(st.st_mode)) {
        goto fail;
    }
#endif
    if (!dj_prepare(j->fd, path, magic)) {
        goto fail;
    }
    unsigned char row[DJ_ROW];
    for (;;) {
        int n = journal_read_bytes(j->fd, row, sizeof(row));
        if (!n) {
            return 1;
        }
        if (n != DJ_ROW || !apply) {
            goto fail;
        }
        DurableRow item;
        if (!dj_decode(row, j->sequence, &item) || !apply(ctx, &item)) {
            goto fail;
        }
        j->sequence++;
    }
fail:
    dj_close(j);
    return 0;
}
/* Appends and retained records have the same on-disk layout. Only the caller
 * chooses the sequence and whether to preserve or generate the timestamp. */
static inline int dj_encode(unsigned char row[DJ_ROW], char kind, uint32_t sequence, uint32_t actor,
                            uint32_t target, uint64_t at, const char *text, size_t n) {
    if (n > DJ_TEXT) {
        return 0;
    }
    memset(row, 0, DJ_ROW);
    row[0] = (unsigned char)kind;
    record_put32(row + 4, sequence);
    record_put32(row + 8, actor);
    record_put32(row + 12, target);
    record_put64(row + 16, at);
    record_put32(row + 24, (uint32_t)n);
    memcpy(row + DJ_TEXT_OFFSET, text, n);
    record_put32(row + DJ_CHECKSUM_OFFSET, dj_sum(row));
    return 1;
}
/**
 * Write one retained row at the snapshot cursor, preserving the supplied time.
 * @param next Borrowed unpublished journal. Discard the snapshot on any failure.
 * @param kind Original event tag or a summary tag.
 * @param actor Actor ID as required by the journal format.
 * @param target Target ID, remapped for retained connections.
 * @param at Original timestamp or zero for a summary.
 * @param text Borrowed NUL-terminated text, at most DJ_TEXT bytes.
 * @return Nonzero on a full write. Reserve the sequence after validation and
 * before I/O. The caller synchronizes the complete snapshot before publication.
 */
static inline int dj_snapshot(Durable *next, char kind, uint32_t actor, uint32_t target,
                              uint64_t at, const char *text) {
    size_t n = strlen(text);
    if (n > DJ_TEXT || next->sequence == UINT32_MAX) {
        return 0;
    }
    unsigned char row[DJ_ROW];
    next->sequence++;
    return dj_encode(row, kind, next->sequence, actor, target, at, text, n) &&
           journal_write_exact(next->fd, row, DJ_ROW);
}
static inline int dj_append(Durable *j, DurableRow *item) {
    size_t n = strlen(item->text);
    if (j->fd < 0 || j->broken || j->sequence == UINT32_MAX || n > DJ_TEXT) {
        return 0;
    }
    unsigned char row[DJ_ROW];
    item->sequence = j->sequence + 1;
    time_t now = time(NULL);
    item->time = now > 0 ? (uint64_t)now : 0;
    if (!dj_encode(row, item->kind, item->sequence, item->actor, item->target, item->time,
                   item->text, n)) {
        return 0;
    }
    if (!dj_append_bytes(j->fd, row, sizeof(row))) {
        j->broken = 1;
        return 0;
    }
    j->sequence++;
    return 1;
}

/** Append and sync one row before reflecting it in the live store.
 * @param journal Journal whose writer must stop on either failure.
 * @param row Caller-owned row. Append supplies its sequence and timestamp.
 * @param apply Required live update. A refusal leaves the durable row in place.
 * @param context Borrowed store state, possibly NULL.
 * @return Nonzero only after both stages succeed. Never retry a rejected row.
 * Complete any recoverable checks or reservations before calling this helper.
 */
static inline int dj_append_apply(Durable *journal, DurableRow *row, DurableApply apply,
                                  void *context) {
    if (!apply || !dj_append(journal, row) || !apply(context, row)) {
        journal->broken = 1;
        return 0;
    }
    return 1;
}
#endif
