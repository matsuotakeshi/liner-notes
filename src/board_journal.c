#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "board_journal.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define SYNC(fd) _commit(fd)
#define CLOSE(fd) _close(fd)
#define READ(fd, b, n) _read(fd, b, (unsigned)(n))
#define WRITE(fd, b, n) _write(fd, b, (unsigned)(n))
#define SEEK(fd, n, w) _lseeki64(fd, n, w)
#else
#include <unistd.h>
#define SYNC(fd) storage_sync(fd)
#define CLOSE(fd) storage_close(fd)
#define READ(fd, b, n) storage_read(fd, b, n)
#define WRITE(fd, b, n) storage_write(fd, b, n)
#define SEEK(fd, n, w) storage_seek(fd, n, w)
#endif

enum { HEADER_BYTES = 8 };

int board_journal_sidecars_ready(const char *path) {
    char marker[HEADER_BYTES];
    if (!storage_probe(path, marker, sizeof(marker)) ||
        memcmp(marker, "RTBOARD5", sizeof(marker))) {
        return 1;
    }
    const char *suffixes[] = {".boardpolicy", ".boardmoves", ".boardaccess"};
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
        char required[4096];
        struct stat st;
        int n = snprintf(required, sizeof(required), "%s%s", path, suffixes[i]);
        if (n <= 0 || (size_t)n >= sizeof(required) || storage_stat(required, &st) ||
            !S_ISREG(st.st_mode) || st.st_size < HEADER_BYTES) {
            return 0;
        }
    }
    return 1;
}

#ifndef _WIN32
/* Persist creation of the directory entry before accepting any posts. */
static int sync_store_parent(const char *path) {
    char *dir = strdup(path);
    if (!dir) {
        return 0;
    }
    char *slash = strrchr(dir, '/');
    if (slash) {
        if (slash == dir) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }
    } else {
        free(dir);
        dir = strdup(".");
        if (!dir) {
            return 0;
        }
    }
    int d = open(dir, O_RDONLY);
    free(dir);
    if (d < 0) {
        return 0;
    }
    int sync_result = storage_sync(d);
    storage_close(d);
    return sync_result == 0;
}
#endif

/* The caller owns the store descriptor even if the lock or sync fails. */
int board_journal_lock(BoardJournal *journal, const char *path) {
#ifdef _WIN32
    journal->fd = _open(path, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE);
    OVERLAPPED ov = {0};
    if (journal->fd < 0) {
        return 0;
    }
    if (!LockFileEx((HANDLE)_get_osfhandle(journal->fd),
                    LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        return 0;
    }
    return 1;
#else
    journal->fd = storage_open(path, O_RDWR | O_CREAT, 0600);
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (journal->fd < 0 || storage_lock(journal->fd, &lock)) {
        return 0;
    }
    return sync_store_parent(path);
#endif
}

void board_journal_close(BoardJournal *journal) {
    if (journal->fd >= 0) {
        CLOSE(journal->fd);
        journal->fd = -1;
    }
}

/* Preserve partial reads so that only EOF at a record boundary ends replay. */
static int read_record(int fd, void *data, size_t length) {
    char *p = data;
    size_t done = 0;
    while (done < length) {
        int got = (int)READ(fd, p + done, length - done);
        if (got < 0) {
            return -1;
        }
        if (!got) {
            break;
        }
        done += (size_t)got;
    }
    return (int)done;
}

static int write_synced(int fd, const void *data, size_t length) {
    const char *p = data;
    while (length) {
        int written = (int)WRITE(fd, p, length);
        if (written <= 0) {
            return 0;
        }
        p += written;
        length -= (size_t)written;
    }
    return SYNC(fd) == 0;
}

int board_journal_header(BoardJournal *journal) {
    char marker[HEADER_BYTES];
    journal->version = 4;
    journal->format5 = 0;
    int bytes = read_record(journal->fd, marker, sizeof(marker));
    if (bytes == 0) {
        return write_synced(journal->fd, "RTBOARD4", HEADER_BYTES);
    }
    if (bytes != HEADER_BYTES || memcmp(marker, "RTBOARD", HEADER_BYTES - 1)) {
        return 0;
    }
    char format = marker[HEADER_BYTES - 1];
    if (format == '5') {
        journal->format5 = 1;
        return 1;
    }
    if (format < '1' || format > '4') {
        return 0;
    }
    journal->version = format - '0';
    return 1;
}

int board_journal_require_v5(BoardJournal *journal) {
    if (journal->format5) {
        return 1;
    }
    if (journal->version != 4 || journal->failed) {
        return 0;
    }
    if (SEEK(journal->fd, 0, SEEK_SET) < 0 ||
        !write_synced(journal->fd, "RTBOARD5", HEADER_BYTES)) {
        journal->failed = 1;
        return 0;
    }
    journal->format5 = 1;
    return 1;
}

BoardJournalRead board_journal_next(BoardJournal *journal, uint32_t expected_id,
                                    BoardRecordBuffer *buffer, BoardRecord *record,
                                    uint64_t *offset) {
    int prefix = read_record(journal->fd, buffer->bytes, BOARD_RECORD_PREFIX);
    if (!prefix) {
        return BOARD_JOURNAL_END;
    }
    if (prefix != BOARD_RECORD_PREFIX || expected_id > CONTENT_ID_MAX) {
        return BOARD_JOURNAL_ERROR;
    }
    size_t size = board_record_size(journal->version, buffer);
    if (!size) {
        return BOARD_JOURNAL_ERROR;
    }
    size_t remaining = size - BOARD_RECORD_PREFIX;
    if (read_record(journal->fd, buffer->bytes + BOARD_RECORD_PREFIX, remaining) !=
            (int)remaining ||
        !board_record_decode(journal->version, buffer, size, expected_id, record)) {
        return BOARD_JOURNAL_ERROR;
    }
    int64_t end = SEEK(journal->fd, 0, SEEK_CUR);
    if (end < HEADER_BYTES + (int64_t)size) {
        return BOARD_JOURNAL_ERROR;
    }
    *offset = (uint64_t)end - size;
    return BOARD_JOURNAL_RECORD;
}

int board_journal_append(BoardJournal *journal, const BoardRecord *record, uint64_t *offset) {
    BoardRecordBuffer buffer;
    size_t size = board_record_encode(journal->version, record, &buffer);
    if (!size) {
        return 0;
    }
    int64_t start = SEEK(journal->fd, 0, SEEK_END);
    if (start < 0 || !write_synced(journal->fd, buffer.bytes, size)) {
        journal->failed = 1;
        return 0;
    }
    *offset = (uint64_t)start;
    return 1;
}
