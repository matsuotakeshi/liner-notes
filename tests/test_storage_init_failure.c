/* Only the storage layer's directory sync fails; SQLite uses its normal VFS. */
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include <assert.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

static int fail_directory_sync;
static int test_sync(int fd) {
    struct stat st;
    if (fail_directory_sync && fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        errno = EIO;
        return -1;
    }
    return fsync(fd);
}

/* FreeBSD headers normalize these macros after choosing their API namespace. */
#undef _POSIX_C_SOURCE
#undef _XOPEN_SOURCE
#define fsync test_sync
#include "../src/storage_sqlite.c"
#undef fsync
#include "db_index.h"

int main(int argc, char **argv) {
    assert(argc == 2);
    fail_directory_sync = 1;
    assert(!storage_init(argv[1]));
    assert(storage_database() == NULL);
    fail_directory_sync = 0;
    assert(storage_init(argv[1]));
    assert(storage_database() != NULL);
    char path[PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s-body", argv[1]);
    assert(written > 0 && written < (int)sizeof(path));
    int stream = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(stream >= 0);
    assert(storage_write(stream, "body", 4) == 4 && storage_sync(stream) == 0);
    char body[5];
    assert(db_read_text(stream, 0, 4, body, sizeof(body)) && !strcmp(body, "body"));
    assert(!db_read_text(stream, 0, 4, body, 4) && !body[0]);
    assert(!db_read_text(stream, UINT64_MAX, 1, body, sizeof(body)) && !body[0]);
    assert(!db_read_text(stream, 1, 4, body, sizeof(body)) && !body[0]);
    assert(!storage_close(stream));
    storage_shutdown();
    assert(storage_database() == NULL);
    return 0;
}
