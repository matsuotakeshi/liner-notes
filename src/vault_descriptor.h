#ifndef LINER_VAULT_DESCRIPTOR_H
#define LINER_VAULT_DESCRIPTOR_H

/** @file
 * @brief Descriptor operations shared by the vault index and payload owners.
 *
 * On POSIX, storage handles and ordinary files can have the same descriptor
 * type. Let storage dispatch both operations, including rollback on close.
 * Windows uses CRT file descriptors. Neither operation implies the other.
 */
#ifdef _WIN32
#include <io.h>
#else
#include "storage_sqlite.h"
#endif

/** @brief Sync a file or commit pending storage changes.
 * @param[in] fd Borrowed descriptor. The caller still owns it after failure.
 * @return Zero on success, nonzero on failure. Closing does not replace this step.
 */
static inline int vault_sync_fd(int fd) {
#ifdef _WIN32
    return _commit(fd);
#else
    return storage_sync(fd);
#endif
}

/** @brief Release an owned descriptor once without retrying.
 * @param[in] fd Descriptor to consume. Unsynced storage changes roll back on close.
 * @return Backend close result, zero on success. Do not reuse fd even on error.
 */
static inline int vault_close_fd(int fd) {
#ifdef _WIN32
    return _close(fd);
#else
    return storage_close(fd);
#endif
}

#endif
