#ifndef LINER_JOURNAL_IO_H
#define LINER_JOURNAL_IO_H

/** @file
 * @brief Bounded journal record and vault block I/O at the current cursor.
 *
 * Borrow the descriptor and buffer for one call. Never seek, sync, lock or
 * close here. A short transfer advances the cursor and the caller decides
 * whether a partial record invalidates its store. No retry on an I/O error.
 */
#include <limits.h>
#include <stddef.h>
#ifdef _WIN32
#include <io.h>
#else
#include "storage_sqlite.h"
#endif

/**
 * @brief Read until the buffer is full or the backend reports EOF.
 * @param[in] fd Borrowed descriptor at the first byte to read.
 * @param[out] buffer Storage for length bytes. A prefix may be filled even on error.
 * @param[in] length Byte count. Zero performs no I/O.
 * @return Bytes read, or -1 on any error or a length above INT_MAX.
 */
static inline int journal_read_bytes(int fd, void *buffer, size_t length) {
    if (length > INT_MAX) {
        return -1;
    }
    unsigned char *bytes = buffer;
    size_t done = 0;
    while (done < length) {
#ifdef _WIN32
        int n = _read(fd, bytes + done, (unsigned)(length - done));
#else
        ssize_t n = storage_read(fd, bytes + done, length - done);
#endif
        if (n < 0) {
            return -1;
        }
        if (!n) {
            break;
        }
        done += (size_t)n;
    }
    return (int)done;
}

/**
 * @brief Write until all bytes are accepted or the backend stops making progress.
 * @param[in] fd Borrowed writable descriptor at the destination offset.
 * @param[in] buffer Source of length bytes. A failure can leave a written prefix.
 * @param[in] length Byte count. Zero performs no I/O.
 * @return Bytes written, or -1 on any error or a length above INT_MAX.
 */
static inline int journal_write_bytes(int fd, const void *buffer, size_t length) {
    if (length > INT_MAX) {
        return -1;
    }
    const unsigned char *bytes = buffer;
    size_t done = 0;
    while (done < length) {
#ifdef _WIN32
        int n = _write(fd, bytes + done, (unsigned)(length - done));
#else
        ssize_t n = storage_write(fd, bytes + done, length - done);
#endif
        if (n < 0) {
            return -1;
        }
        if (!n) {
            break;
        }
        done += (size_t)n;
    }
    return (int)done;
}

/**
 * @brief Require a complete record at the current position.
 * @param[in] fd Borrowed readable descriptor.
 * @param[out] buffer Storage for length bytes. Discard the contents on failure.
 * @param[in] length Record size in bytes, at most INT_MAX.
 * @return Nonzero for a complete read, including an empty request. Early EOF fails.
 */
static inline int journal_read_exact(int fd, void *buffer, size_t length) {
    int n = journal_read_bytes(fd, buffer, length);
    return n >= 0 && (size_t)n == length;
}

/**
 * @brief Require a complete write without syncing or rolling back a prefix.
 * @param[in] fd Borrowed writable descriptor.
 * @param[in] buffer Source of length bytes.
 * @param[in] length Record size in bytes, at most INT_MAX.
 * @return Nonzero if all bytes were accepted, including an empty request.
 */
static inline int journal_write_exact(int fd, const void *buffer, size_t length) {
    int n = journal_write_bytes(fd, buffer, length);
    return n >= 0 && (size_t)n == length;
}

#endif
