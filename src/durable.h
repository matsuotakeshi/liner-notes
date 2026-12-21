#include "storage_sqlite.h"
#ifndef DURABLE_H
#define DURABLE_H
/* Independent append journals. Sync before acknowledgement; refuse damaged tails. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define DJ_OPEN(p) _open(p, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE)
#define DJ_READ _read
#define DJ_WRITE _write
#define DJ_CLOSE _close
#define DJ_SYNC _commit
#define DJ_SEEK _lseeki64
#else
#include <unistd.h>
#define DJ_OPEN(p) storage_open(p, O_RDWR | O_CREAT | O_NOFOLLOW, 0600)
#define DJ_READ storage_read
#define DJ_WRITE storage_write
#define DJ_CLOSE storage_close
#define DJ_SYNC storage_sync
#define DJ_SEEK storage_seek
#endif
#define DJ_TEXT 3000
#define DJ_ROW 4096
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
static inline uint32_t dj_get(const unsigned char *p) {
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void dj_put(unsigned char *p, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        p[i] = (unsigned char)(v >> (8 * i));
    }
}
static inline uint32_t dj_checksum(const unsigned char *p, size_t bytes) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < bytes; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}
static inline uint32_t dj_sum(const unsigned char *p) {
    return dj_checksum(p, DJ_ROW - 4);
}
static inline int dj_io(int fd, unsigned char *p, size_t n, int writing) {
    size_t done = 0;
    while (done < n) {
        int k = writing ? (int)DJ_WRITE(fd, p + done, (unsigned)(n - done))
                        : (int)DJ_READ(fd, p + done, (unsigned)(n - done));
        if (k < 0) {
            return -1;
        }
        if (!k) {
            break;
        }
        done += (size_t)k;
    }
    return (int)done;
}
static inline void dj_close(Durable *j) {
    if (j->fd >= 0) {
        DJ_CLOSE(j->fd);
    }
    j->fd = -1;
}
#ifndef _WIN32
static inline int dj_sync_parent(const char *path) {
    char directory[4096];
    if (strlen(path) >= sizeof(directory)) {
        return 0;
    }
    strcpy(directory, path);
    char *slash = strrchr(directory, '/');
    if (!slash) {
        strcpy(directory, ".");
    } else if (slash == directory) {
        slash[1] = 0;
    } else {
        *slash = 0;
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
/* Caller owns the newly opened descriptor, including on failure. Preserve each
 * store's open policy. Successful preparation leaves the cursor at row one. */
static inline int dj_prepare(int fd, const char *path, const char magic[8]) {
#ifdef _WIN32
    (void)path;
    OVERLAPPED ov = {0};
    if (!LockFileEx((HANDLE)_get_osfhandle(fd), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                    0, 1, 0, &ov)) {
        return 0;
    }
#else
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (storage_lock(fd, &lock) || !dj_sync_parent(path)) {
        return 0;
    }
#endif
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
static inline int dj_open(Durable *j, const char *path, const char magic[8],
                          int (*apply)(void *, const DurableRow *), void *ctx) {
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
    unsigned char row[DJ_ROW] = {0};
    int n;
    while ((n = dj_io(j->fd, row, sizeof(row), 0)) != 0) {
        uint32_t len = dj_get(row + 24);
        if (n != DJ_ROW || row[1] || row[2] || row[3] || len > DJ_TEXT ||
            memchr(row + 28, 0, len) || dj_sum(row) != dj_get(row + DJ_ROW - 4) ||
            j->sequence == UINT32_MAX || dj_get(row + 4) != j->sequence + 1) {
            goto fail;
        }
        for (size_t i = 28 + len; i < DJ_ROW - 4; i++) {
            if (row[i]) {
                goto fail;
            }
        }
        DurableRow item = {0};
        item.kind = (char)row[0];
        item.sequence = dj_get(row + 4);
        item.actor = dj_get(row + 8);
        item.target = dj_get(row + 12);
        item.time = dj_get(row + 16) | ((uint64_t)dj_get(row + 20) << 32);
        memcpy(item.text, row + 28, len);
        if (!apply(ctx, &item)) {
            goto fail;
        }
        j->sequence++;
    }
    return 1;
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
    dj_put(row + 4, sequence);
    dj_put(row + 8, actor);
    dj_put(row + 12, target);
    dj_put(row + 16, (uint32_t)at);
    dj_put(row + 20, (uint32_t)(at >> 32));
    dj_put(row + 24, (uint32_t)n);
    memcpy(row + 28, text, n);
    dj_put(row + DJ_ROW - 4, dj_sum(row));
    return 1;
}
static inline int dj_snapshot(int fd, char kind, uint32_t sequence, uint32_t actor, uint32_t target,
                              uint64_t at, const char *text, size_t n) {
    unsigned char row[DJ_ROW];
    return dj_encode(row, kind, sequence, actor, target, at, text, n) &&
           dj_io(fd, row, DJ_ROW, 1) == DJ_ROW;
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
#endif
