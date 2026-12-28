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

/** Borrow fd and return zero on successful sync. The caller still owns fd. */
static inline int vault_sync_fd(int fd) {
#ifdef _WIN32
    return _commit(fd);
#else
    return storage_sync(fd);
#endif
}

/** Consume one owned descriptor. Return the backend result without retrying. */
static inline int vault_close_fd(int fd) {
#ifdef _WIN32
    return _close(fd);
#else
    return storage_close(fd);
#endif
}

#endif
