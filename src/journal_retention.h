/** @file
 * @brief Sibling paths and exclusive file creation for journal retention.
 */
#ifndef LINER_JOURNAL_RETENTION_H
#define LINER_JOURNAL_RETENTION_H

#include "hex_lower.h"
#include <fcntl.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#endif

/** Build a snapshot name without opening the file. Keep the marker recognized by storage.
 * @param path Borrowed path of the live journal.
 * @param temporary Separate output buffer, valid only on success.
 * @param capacity Output bytes including the terminator.
 * @return Nonzero if randomness was available and the complete path fits.
 */
static inline int journal_retention_path(const char *path, char *temporary, size_t capacity) {
    unsigned char random[8];
    char suffix[sizeof(random) * 2 + 1];
    if (RAND_bytes(random, sizeof(random)) != 1) {
        return 0;
    }
    hex_lower_encode(suffix, random, sizeof(random));
    int size = snprintf(temporary, capacity, "%s.retaining-%s", path, suffix);
    return size > 0 && (size_t)size < capacity;
}

/** Create a private snapshot for stores that write directly to a descriptor.
 * @param path Borrowed path of the live journal.
 * @param temporary Separate buffer for the new path, valid only on success.
 * @param capacity Output bytes including the terminator.
 * @return Descriptor owned by the caller, or -1 without replacing an existing file.
 */
static inline int journal_retention_open(const char *path, char *temporary, size_t capacity) {
    if (!journal_retention_path(path, temporary, capacity)) {
        return -1;
    }
#ifdef _WIN32
    return _open(temporary, _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    return open(temporary, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
#endif
}

#endif
