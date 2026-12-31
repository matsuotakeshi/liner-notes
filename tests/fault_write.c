/* Test-only short-write shim: constrain sequential journal writes, not SQLite
 * pwrite() calls. Never linked into, or enabled by, the production runtime. */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <dlfcn.h>
static ssize_t (*next_write)(int, const void *, size_t);
static uint64_t ceiling;
static int enabled;
__attribute__((constructor)) static void setup(void) {
    next_write = (ssize_t (*)(int, const void *, size_t))dlsym(RTLD_NEXT, "write");
    const char *s = getenv("LINER_TEST_JOURNAL_LIMIT");
    if (s) {
        enabled = 1;
        ceiling = strtoull(s, NULL, 10);
    }
}

/* For append-only journals the current seek position need not be the write offset. */
static off_t journal_position(int fd) {
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        return -1;
    }
    off_t pos = lseek(fd, 0, SEEK_CUR);
    int flags = fcntl(fd, F_GETFL);
    if (flags >= 0 && (flags & O_APPEND)) {
        return st.st_size;
    }
    return pos;
}

ssize_t write(int fd, const void *data, size_t size) {
    if (!next_write) {
        errno = ENOSYS;
        return -1;
    }
    if (!enabled || !size) {
        return next_write(fd, data, size);
    }
    off_t pos = journal_position(fd);
    if (pos < 0) {
        return next_write(fd, data, size);
    }
    if ((uint64_t)pos >= ceiling) {
        errno = EFBIG;
        return -1;
    }
    uint64_t remaining = ceiling - (uint64_t)pos;
    if (size > remaining) {
        size = (size_t)remaining;
    }
    return next_write(fd, data, size);
}
