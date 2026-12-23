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

static void reopen_body(const char *path) {
    assert(storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600) < 0);
    int stream = storage_open(path, O_RDWR | O_APPEND, 0);
    assert(stream >= 0 && storage_seek(stream, 0, SEEK_CUR) == 4);
    assert(storage_write(stream, "!", 1) == 1 && !storage_sync(stream));
    assert(storage_write(stream, "discard", 7) == 7);
    assert(!storage_close(stream));
    stream = storage_open(path, O_RDONLY, 0);
    char body[8];
    assert(stream >= 0 && storage_read(stream, body, sizeof(body)) == 5);
    assert(!memcmp(body, "body!", 5));
    assert(storage_write(stream, "?", 1) < 0);
    assert(!storage_close(stream));
}

/* Fail the row deletion inside the caller's transaction, not the initial open. */
static void reject_block_delete(int reject) {
    sqlite3 *db = NULL;
    assert(connection(&db));
    const char *statement = reject ? "CREATE TRIGGER reject_blocks BEFORE DELETE ON blocks "
                                     "BEGIN SELECT RAISE(ABORT,'retain blocks'); END"
                                   : "DROP TRIGGER reject_blocks";
    assert(sql(db, statement));
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void import_and_replace(const char *path) {
    static unsigned char payload[65539], copy[sizeof(payload)];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (unsigned char)(i * 17);
    }
    int source = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(source >= 0 && write(source, payload, sizeof(payload)) == (ssize_t)sizeof(payload));
    assert(!close(source));
    assert(storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600) < 0);
    assert(storage_probe(path, copy, sizeof(copy)) && !memcmp(payload, copy, sizeof(copy)));
    source = open(path, O_WRONLY | O_TRUNC, 0);
    assert(source >= 0 && write(source, "next", 4) == 4 && !close(source));
    char target[PATH_MAX];
    int n = snprintf(target, sizeof(target), "%s-replaced", path);
    assert(n > 0 && n < (int)sizeof(target));
    assert(!storage_rename(path, target));
    assert(access(path, F_OK) < 0 && errno == ENOENT);
    assert(storage_probe(target, copy, 4) && !memcmp(copy, "next", 4));
    assert(storage_probe(path, copy, sizeof(copy)) && !memcmp(payload, copy, sizeof(copy)));

    source = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(source >= 0 && write(source, "retry", 5) == 5 && !close(source));
    reject_block_delete(1);
    assert(storage_rename(path, target) < 0);
    assert(access(path, F_OK) == 0);
    assert(storage_probe(target, copy, 4) && !memcmp(copy, "next", 4));
    reject_block_delete(0);
    assert(!storage_rename(path, target));
    assert(access(path, F_OK) < 0 && errno == ENOENT);
    assert(storage_probe(target, copy, 5) && !memcmp(copy, "retry", 5));
}

static void structured_import(const char *database_path) {
    assert(!storage_init_structured(database_path));
    assert(!storage_database());
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s-structured", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    assert(storage_init_structured(path));
    const char *slash = strrchr(database_path, '/');
    assert(slash);
    n = snprintf(path, sizeof(path), "%.*s/index.dat", (int)(slash - database_path), database_path);
    assert(n > 0 && n < (int)sizeof(path));
    int index_fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(index_fd >= 0 && write(index_fd, "LNVLT001x", 9) == 9 && !close(index_fd));
    assert(storage_open(path, O_RDONLY, 0) < 0);
    index_fd = open(path, O_WRONLY | O_TRUNC, 0);
    assert(index_fd >= 0 && write(index_fd, "LNVLT001", 8) == 8 && !close(index_fd));
    reject_block_delete(1);
    assert(storage_open(path, O_RDONLY, 0) < 0);
    assert(access(path, F_OK) == 0);
    reject_block_delete(0);
    char header[8];
    assert(storage_probe(path, header, sizeof(header)) && !memcmp(header, "LNVLT001", 8));
    storage_shutdown();
}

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
    reopen_body(path);
    written = snprintf(path, sizeof(path), "%s-import", argv[1]);
    assert(written > 0 && written < (int)sizeof(path));
    import_and_replace(path);
    storage_shutdown();
    assert(storage_database() == NULL);
    structured_import(argv[1]);
    return 0;
}
