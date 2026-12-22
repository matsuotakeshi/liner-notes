#ifndef LINER_JOURNAL_LOCK_H
#define LINER_JOURNAL_LOCK_H

#include "storage_sqlite.h"
#include <stdio.h>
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

#endif
