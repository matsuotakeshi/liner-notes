#ifndef LINER_JOURNAL_LOCK_H
#define LINER_JOURNAL_LOCK_H

/** @file
 * @brief Nonblocking journal exclusion and POSIX directory synchronization.
 * The caller owns the descriptor and must close it on every exit path.
 */
#include "storage_sqlite.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#endif

/**
 * @brief Try the existing exclusive journal lock without waiting.
 * @param[in] fd Open writable descriptor. The caller retains ownership on either outcome.
 * @return Nonzero on success. The caller must close the descriptor to release the lock.
 *
 * Windows reserves byte zero. POSIX requests the whole file from offset zero
 * through future writes. Keep SQLite handles on the storage backend's lock path.
 * Opening the file and syncing its parent are separate store-specific decisions.
 */
static inline int journal_try_lock(int fd) {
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

#ifndef _WIN32
/**
 * @brief Sync the parent directory before accepting writes or publishing a replacement.
 * @param[in] path Journal path shorter than 4096 bytes, excluding the terminator.
 * @return Nonzero if the directory opened and synced. The journal lock is unchanged.
 */
static inline int journal_sync_parent(const char *path) {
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

/**
 * @brief Acquire exclusive access before syncing a newly created entry on POSIX.
 * @param[in] fd Open journal. The caller must close it even if parent sync fails.
 * @param[in] path Journal path in the store's 4096-byte buffer.
 * @return Nonzero if replay or header initialization may begin.
 */
static inline int journal_lock_and_sync_parent(int fd, const char *path) {
    if (!journal_try_lock(fd)) {
        return 0;
    }
#ifdef _WIN32
    (void)path;
    return 1;
#else
    return journal_sync_parent(path);
#endif
}

#endif
