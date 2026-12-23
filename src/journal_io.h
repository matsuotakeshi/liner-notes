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

/** Fill up to length bytes. Return the count at EOF, or -1 on any error,
 * including an error after a prefix. Reject lengths above INT_MAX before I/O.
 * The output buffer must hold length bytes and may be partially filled on error.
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

/** Write from a borrowed buffer of length bytes. Return the count if the
 * backend stops making progress, or -1 on any error or length above INT_MAX.
 * A failure can leave a written prefix. Zero length performs no I/O.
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

/** As journal_read_bytes, but require a complete record. EOF is not success. */
static inline int journal_read_exact(int fd, void *buffer, size_t length) {
    int n = journal_read_bytes(fd, buffer, length);
    return n >= 0 && (size_t)n == length;
}

/** As journal_write_bytes, but succeed only when all bytes have been written. */
static inline int journal_write_exact(int fd, const void *buffer, size_t length) {
    int n = journal_write_bytes(fd, buffer, length);
    return n >= 0 && (size_t)n == length;
}

#endif
