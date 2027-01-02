#include "storage_sqlite.h"
#ifndef DURABLE_H
#define DURABLE_H
#include "event_frame.h"
/** @file
 * @brief Independent append journals. Sync before acknowledgement and refuse damaged tails.
 */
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
/** @brief Open or create a writable journal without truncation. */
#define DJ_OPEN(p) _open(p, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE)
/** @brief Write through the platform descriptor interface. */
#define DJ_WRITE _write
/** @brief Release a journal descriptor. */
#define DJ_CLOSE _close
/** @brief Synchronize the journal before reporting success. */
#define DJ_SYNC _commit
/** @brief Reposition the journal cursor. */
#define DJ_SEEK _lseeki64
#else
#include <unistd.h>
/** @brief Open or create a writable journal without truncation. */
#define DJ_OPEN(p) storage_open(p, O_RDWR | O_CREAT | O_NOFOLLOW, 0600)
/** @brief Write through the platform descriptor interface. */
#define DJ_WRITE storage_write
/** @brief Release a journal descriptor. */
#define DJ_CLOSE storage_close
/** @brief Synchronize the journal before reporting success. */
#define DJ_SYNC storage_sync
/** @brief Reposition the journal cursor. */
#define DJ_SEEK storage_seek
#endif
/** @brief Descriptor and append state owned by one store. */
typedef struct {
    int fd;            /**< Open descriptor or a negative value when closed. */
    int broken;        /**< A failed update prohibits further appends. */
    uint32_t sequence; /**< Last accepted sequence, or last reserved snapshot number. */
} Durable;

/** @brief In-memory event. The fixed-length encoding is independent of this layout. */
typedef struct {
    char kind;              /**< Store-defined event tag. */
    uint32_t sequence;      /**< One-based position in the journal. */
    uint32_t actor;         /**< Actor interpreted by the store. */
    uint32_t target;        /**< Target interpreted by the store. */
    uint64_t time;          /**< Stored time or zero for an undated event. */
    char text[DJ_TEXT + 1]; /**< Store-specific NUL-terminated payload. */
} DurableRow;

/** Synchronous store operation. Borrow the row only for the duration of this call. */
typedef int (*DurableApply)(void *context, const DurableRow *row);

/** @brief Check the encoded bytes preceding the checksum field.
 * @param[in] p Borrowed record with at least DJ_CHECKSUM_OFFSET bytes.
 * @return Legacy checksum over that prefix.
 */
static inline uint32_t dj_sum(const unsigned char *p) {
    return record_fnv1a(p, DJ_CHECKSUM_OFFSET);
}
/** @brief Transfer bytes at the current cursor without seeking or syncing.
 * @param fd Borrowed journal descriptor.
 * @param[in,out] p Buffer of n bytes, filled on read or borrowed on write.
 * @param n Requested byte count, at most INT_MAX.
 * @param writing Nonzero to write, zero to read.
 * @return Number transferred or -1 on error. A prefix may already have moved.
 */
static inline int dj_io(int fd, unsigned char *p, size_t n, int writing) {
    return writing ? journal_write_bytes(fd, p, n) : journal_read_bytes(fd, p, n);
}
/** @brief Close an owned descriptor if open, ignoring close errors.
 * @param[in,out] j Initialized journal. Only the descriptor is reset to -1.
 */
static inline void dj_close(Durable *j) {
    if (j->fd >= 0) {
        DJ_CLOSE(j->fd);
    }
    j->fd = -1;
}

/** @brief Replace a journal with a synchronized snapshot. The caller decides when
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
/** @brief Transfer a published snapshot to a store that keeps its working index.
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

/** @brief Lock and check or initialize the journal header.
 * @param fd Newly opened descriptor at offset zero, owned by the caller even on failure.
 * @param[in] path Journal path for POSIX directory synchronization.
 * @param[in] magic Eight expected header bytes.
 * @return Nonzero with the cursor at row one. On failure close the descriptor
 *         even if the lock was acquired or part of a new header was written.
 */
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
/** @brief Seek to the end, append a bounded record and sync it.
 * @param fd Borrowed writable descriptor.
 * @param[in] row Source of the encoded bytes.
 * @param bytes Number of bytes to write, at most DJ_ROW.
 * @return Nonzero after a complete synchronized write. The owning store must
 *         stop appending on failure because a partial or unsynced row may remain.
 */
static inline int dj_append_bytes(int fd, unsigned char *row, size_t bytes) {
    return bytes <= DJ_ROW && DJ_SEEK(fd, 0, SEEK_END) >= 0 &&
           dj_io(fd, row, bytes, 1) == (int)bytes && !DJ_SYNC(fd);
}

/** @brief Validate a complete record without changing the journal or its indexes.
 * @param row Borrowed DJ_ROW bytes, including the checksum.
 * @param previous Sequence of the last accepted record, initially zero.
 * @param item Receives a copy with zero-terminated text only on success.
 * @return Nonzero for a well-formed consecutive row. The store validates its meaning.
 */
static inline int dj_decode(const unsigned char row[DJ_ROW], uint32_t previous, DurableRow *item) {
    uint32_t len = record_get32(row + DJ_TEXT_OFFSET - 4);
    if (row[1] || row[2] || row[3] || len > DJ_TEXT || memchr(row + DJ_TEXT_OFFSET, 0, len)) {
        return 0;
    }
    uint32_t sequence = record_get32(row + 4);
    if (dj_sum(row) != record_get32(row + DJ_CHECKSUM_OFFSET) || previous == UINT32_MAX ||
        sequence != previous + 1) {
        return 0;
    }
    if (!record_zero_range(row, DJ_TEXT_OFFSET + len, DJ_CHECKSUM_OFFSET)) {
        return 0;
    }
    memset(item, 0, sizeof(*item));
    item->kind = (char)row[0];
    item->sequence = sequence;
    item->actor = record_get32(row + DJ_ACTOR_OFFSET);
    item->target = record_get32(row + DJ_TARGET_OFFSET);
    item->time = record_get64(row + DJ_TIME_OFFSET);
    memcpy(item->text, row + DJ_TEXT_OFFSET, len);
    return 1;
}

/** @brief Open and replay a journal in order. On failure close the descriptor without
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
/** @brief Encode the shared layout for appends and retained records.
 * @param[out] row Separate DJ_ROW-byte destination, unchanged on failure.
 * @param kind Store-defined tag.
 * @param sequence One-based position chosen by the caller.
 * @param actor Actor ID interpreted by the store.
 * @param target Target ID interpreted by the store.
 * @param at Stored time chosen by the caller.
 * @param[in] text Borrowed payload without embedded NUL, validated by the caller.
 * @param n Number of payload bytes, excluding the terminator.
 * @return Zero for payloads longer than DJ_TEXT. Otherwise the record is complete.
 */
static inline int dj_encode(unsigned char row[DJ_ROW], char kind, uint32_t sequence, uint32_t actor,
                            uint32_t target, uint64_t at, const char *text, size_t n) {
    if (n > DJ_TEXT) {
        return 0;
    }
    memset(row, 0, DJ_ROW);
    row[0] = (unsigned char)kind;
    record_put32(row + 4, sequence);
    record_put32(row + DJ_ACTOR_OFFSET, actor);
    record_put32(row + DJ_TARGET_OFFSET, target);
    record_put64(row + DJ_TIME_OFFSET, at);
    record_put32(row + DJ_TEXT_OFFSET - 4, (uint32_t)n);
    memcpy(row + DJ_TEXT_OFFSET, text, n);
    record_put32(row + DJ_CHECKSUM_OFFSET, dj_sum(row));
    return 1;
}
/**
 * @brief Write one retained row at the snapshot cursor, preserving the supplied time.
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
/** @brief Append a live event with a new sequence number and timestamp.
 * @param[in,out] j Open journal. An I/O failure marks it broken.
 * @param[in,out] item Store-validated row with terminated text. Sequence and time
 *        may be set even if the write subsequently fails.
 * @return Nonzero only after syncing and advancing the journal sequence.
 */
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

/** @brief Append and sync one row before reflecting it in the live store.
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
