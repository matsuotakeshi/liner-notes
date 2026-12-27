#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "storage_sqlite.h"
#include <sqlite3.h>
#include <openssl/evp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#include <limits.h>

#define BLOCK 4096
typedef struct Store {
    int fd, dirty, readonly, broken;
    sqlite3 *db;
    sqlite3_int64 id, length, position;
    int kind;
    sqlite3_int64 committed, row_at;
    size_t row_bytes;
    unsigned char *row_cache;
    sqlite3_stmt *get_block, *put_block, *delete_blocks;
    sqlite3_stmt *get_length, *put_length, *put_header;
    struct Store *next;
} Store;
static char database[PATH_MAX], directory[PATH_MAX];
static int owner = -1;
static Store *handles;
static pthread_mutex_t registry = PTHREAD_MUTEX_INITIALIZER;
const char *storage_database(void) {
    return owner >= 0 ? database : NULL;
}
static int sql(sqlite3 *db, const char *text) {
    return sqlite3_exec(db, text, NULL, NULL, NULL) == SQLITE_OK;
}
#include "storage_records.inc"
static int rows_flush(Store *s);
static int connection(sqlite3 **db) {
    if (sqlite3_open_v2(database, db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        NULL) != SQLITE_OK)
        return 0;
    sqlite3_busy_timeout(*db, 5000);
    return sql(*db, "PRAGMA synchronous=FULL;PRAGMA foreign_keys=ON;PRAGMA cache_size=-512;");
}
static Store *lookup(int fd) {
    pthread_mutex_lock(&registry);
    Store *s = handles;
    while (s && s->fd != fd)
        s = s->next;
    pthread_mutex_unlock(&registry);
    return s;
}
int storage_lock(int fd, struct flock *lock) {
    return lookup(fd) ? 0 : fcntl(fd, F_SETLK, lock);
}
static int absolute_path(const char *path, char full[PATH_MAX]) {
    if (*path == '/') {
        if (strlen(path) >= PATH_MAX) {
            return 0;
        }
        strcpy(full, path);
    } else {
        if (!getcwd(full, PATH_MAX)) {
            return 0;
        }
        size_t n = strlen(full);
        if (snprintf(full + n, PATH_MAX - n, "/%s", path) >= (int)(PATH_MAX - n)) {
            return 0;
        }
    }
    return 1;
}
static int key_for(const char *path, char out[PATH_MAX]) {
    char full[PATH_MAX];
    if (!absolute_path(path, full)) {
        return 0;
    }
    /* Normalize components without following symlinks or requiring a new file. */
    char normalized[PATH_MAX] = "";
    char *save = NULL;
    for (char *p = strtok_r(full, "/", &save); p; p = strtok_r(NULL, "/", &save)) {
        if (!strcmp(p, ".")) {
            continue;
        }
        if (!strcmp(p, "..")) {
            char *last = strrchr(normalized, '/');
            if (!last) {
                return 0;
            }
            *last = 0;
            continue;
        }
        size_t n = strlen(normalized);
        if (snprintf(normalized + n, sizeof(normalized) - n, "/%s", p) >=
            (int)(sizeof(normalized) - n)) {
            return 0;
        }
    }
    size_t n = strlen(directory);
    if (!strncmp(normalized, directory, n) && normalized[n] == '/') {
        strcpy(out, normalized + n + 1);
    } else if (snprintf(out, PATH_MAX, "external%s", normalized) >= PATH_MAX) {
        return 0;
    }
    return 1;
}
int storage_init_structured(const char *path) {
    structured_requested = 1;
    int ok = storage_init(path);
    structured_requested = 0;
    return ok;
}
static int database_paths(const char *path) {
    char full[PATH_MAX];
    if (!absolute_path(path, full)) {
        return 0;
    }
    strcpy(directory, full);
    char *slash = strrchr(directory, '/');
    if (!slash) {
        return 0;
    }
    char filename[PATH_MAX];
    strcpy(filename, slash + 1);
    if (!*filename) {
        return 0;
    }
    if (slash == directory) {
        slash[1] = 0;
    } else {
        *slash = 0;
    }
    char *canonical = realpath(directory, NULL);
    if (!canonical) {
        return 0;
    }
    if (strlen(canonical) >= sizeof(directory)) {
        free(canonical);
        return 0;
    }
    strcpy(directory, canonical);
    free(canonical);
    if (snprintf(database, sizeof(database), "%s/%s", !strcmp(directory, "/") ? "" : directory,
                 filename) >= (int)sizeof(database)) {
        return 0;
    }
    return 1;
}
static int acquire_owner(void) {
    struct stat st;
    char lock[PATH_MAX];
    if (snprintf(lock, sizeof(lock), "%s.lock", database) >= (int)sizeof(lock)) {
        return 0;
    }
    owner = open(lock, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    if (owner < 0) {
        return 0;
    }
    struct flock instance_lock = {0};
    instance_lock.l_type = F_WRLCK;
    instance_lock.l_whence = SEEK_SET;
    if (fstat(owner, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        fcntl(owner, F_SETLK, &instance_lock)) {
        close(owner);
        owner = -1;
        return 0;
    }
    return 1;
}
static int prepare_database_file(void) {
    int initial = open(database, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    if (initial < 0) {
        return 0;
    }
    int ok = fchmod(initial, 0600) == 0;
    close(initial);
    return ok;
}
static int initialize_schema(int is_new) {
    sqlite3 *db = NULL;
    int ok =
        connection(&db) &&
        sql(db,
            "PRAGMA journal_mode=WAL;BEGIN IMMEDIATE;CREATE TABLE IF NOT EXISTS storage_meta(id INTEGER PRIMARY KEY CHECK(id=1),version INTEGER NOT NULL,uuid BLOB NOT NULL);INSERT OR IGNORE INTO storage_meta VALUES(1,1,randomblob(16));CREATE TABLE IF NOT EXISTS streams(id INTEGER PRIMARY KEY,name TEXT UNIQUE NOT NULL,length INTEGER NOT NULL DEFAULT 0,revision INTEGER NOT NULL DEFAULT 0);CREATE TABLE IF NOT EXISTS blocks(stream INTEGER NOT NULL REFERENCES streams(id) ON DELETE CASCADE,number INTEGER NOT NULL,value BLOB NOT NULL CHECK(length(value)=4096),PRIMARY KEY(stream,number)) WITHOUT ROWID;COMMIT;");
    int creating = ok && structured_requested && is_new;
    if (creating) {
        ok = sql(db, "BEGIN IMMEDIATE;UPDATE storage_meta SET version=5 WHERE id=1");
    }
    sqlite3_stmt *q = NULL;
    if (ok) {
        ok = sqlite3_prepare_v2(db, "SELECT version FROM storage_meta WHERE id=1", -1, &q, NULL) ==
                 SQLITE_OK &&
             sqlite3_step(q) == SQLITE_ROW;
        if (ok) {
            storage_version = sqlite3_column_int(q, 0);
            ok = (storage_version >= 1 && storage_version <= 5) &&
                 (!structured_requested || storage_version >= 2);
        }
    }
    sqlite3_finalize(q);
    if (ok && storage_version >= 2) {
        ok = row_schema(db);
    }
    if (creating) {
        if (ok) {
            ok = sql(db, "COMMIT");
        }
        if (!ok) {
            sql(db, "ROLLBACK");
        }
    }
    if (db) {
        sqlite3_close(db);
    }
    return ok;
}
static int sync_database_directory(void) {
    int dirfd = open(directory, O_RDONLY);
    if (dirfd < 0) {
        return 0;
    }
    int synced = fsync(dirfd);
    close(dirfd);
    return synced == 0;
}
int storage_init(const char *path) {
    if (owner >= 0 || !path || !*path) {
        return 0;
    }
    struct stat st;
    if (!lstat(path, &st) && (!S_ISREG(st.st_mode) || st.st_nlink != 1)) {
        return 0;
    }
    if (!database_paths(path) || !acquire_owner()) {
        return 0;
    }
    int is_new = lstat(database, &st) != 0;
    if (!prepare_database_file()) {
        close(owner);
        owner = -1;
        return 0;
    }
    if (initialize_schema(is_new) && chmod(database, 0600) == 0 && sync_database_directory()) {
        return 1;
    }
    close(owner);
    owner = -1;
    database[0] = directory[0] = 0;
    return 0;
}
/* Each slot belongs to this open stream and is finalized by release_stream_buffers.
 * A failed lookup or update must return to the caller's transaction handler. */
static sqlite3_stmt *stream_statement(Store *s, sqlite3_stmt **slot, const char *query) {
    if (!*slot && sqlite3_prepare_v2(s->db, query, -1, slot, NULL) != SQLITE_OK) {
        return NULL;
    }
    if (sqlite3_bind_int64(*slot, 1, s->id) != SQLITE_OK) {
        sqlite3_finalize(*slot);
        *slot = NULL;
        return NULL;
    }
    return *slot;
}

static int reset_stream_statement(sqlite3_stmt *q) {
    /* A failed step can retain the caller's SQLITE_STATIC block or header. */
    int reset = sqlite3_reset(q);
    int cleared = sqlite3_clear_bindings(q);
    return reset == SQLITE_OK && cleared == SQLITE_OK;
}

static int length_refresh(Store *s) {
    sqlite3_stmt *q = stream_statement(s, &s->get_length, "SELECT length FROM streams WHERE id=?");
    if (!q) {
        return 0;
    }
    int found = sqlite3_step(q) == SQLITE_ROW;
    if (found) {
        s->length = sqlite3_column_int64(q, 0);
    }
    return reset_stream_statement(q) && found;
}

static int block_read(Store *s, sqlite3_int64 number, unsigned char data[BLOCK]) {
    const char *query = "SELECT value FROM blocks WHERE stream=? AND number=?";
    sqlite3_stmt *q = stream_statement(s, &s->get_block, query);
    if (!q) {
        return 0;
    }
    int rc = sqlite3_bind_int64(q, 2, number);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(q);
    }
    int valid = rc == SQLITE_ROW && sqlite3_column_bytes(q, 0) == BLOCK;
    if (valid) {
        memcpy(data, sqlite3_column_blob(q, 0), BLOCK);
    }
    if (!reset_stream_statement(q)) {
        return 0;
    }
    if (rc != SQLITE_DONE) {
        return valid;
    }
    if (s->kind) {
        return row_block(s, number, data);
    }
    memset(data, 0, BLOCK);
    return number * BLOCK >= s->length;
}

/* Release bindings even when a later parameter or the write itself fails.
 * The caller owns the transaction and decides whether to roll it back. */
static int finish_stream_write(sqlite3_stmt *q, int bound) {
    int done = bound && sqlite3_step(q) == SQLITE_DONE;
    return reset_stream_statement(q) && done;
}

static int block_write(Store *s, sqlite3_int64 number, const unsigned char data[BLOCK]) {
    const char *query = "INSERT INTO blocks VALUES(?,?,?) ON CONFLICT(stream,number) "
                        "DO UPDATE SET value=excluded.value";
    sqlite3_stmt *q = stream_statement(s, &s->put_block, query);
    if (!q) {
        return 0;
    }
    int bound = sqlite3_bind_int64(q, 2, number) == SQLITE_OK &&
                sqlite3_bind_blob(q, 3, data, BLOCK, SQLITE_STATIC) == SQLITE_OK;
    return finish_stream_write(q, bound);
}

typedef struct {
    sqlite3_int64 number;
    size_t offset;
    size_t bytes;
} BlockSlice;

/* Narrow only the within-block offset. The caller advances after successful I/O. */
static BlockSlice block_slice(sqlite3_int64 position, size_t remaining) {
    size_t offset = (size_t)(position % BLOCK);
    size_t available = BLOCK - offset;
    return (BlockSlice){position / BLOCK, offset, remaining < available ? remaining : available};
}

/* Only failures that invalidate this handle belong here. A rejected request
 * such as a write through a read-only handle does not poison the stream. */
static int fail_stream(Store *s) {
    s->broken = 1;
    errno = EIO;
    return -1;
}

ssize_t storage_write(int fd, const void *data, size_t bytes) {
    Store *s = lookup(fd);
    if (!s) {
        return write(fd, data, bytes);
    }
    if (s->broken || s->readonly || bytes > (size_t)SSIZE_MAX ||
        s->position > INT64_MAX - (sqlite3_int64)bytes || s->position > s->length) {
        errno = EIO;
        return -1;
    }
    if (!s->dirty) {
        if (!sql(s->db, "BEGIN IMMEDIATE") || !length_refresh(s)) {
            return fail_stream(s);
        }
        s->dirty = 1;
        s->committed = s->length;
    }
    if (s->kind && s->position < s->committed && !(s->position == 0 && bytes == 8)) {
        return fail_stream(s);
    }
    size_t done = 0;
    unsigned char block[BLOCK];
    while (done < bytes) {
        BlockSlice part = block_slice(s->position, bytes - done);
        if (!block_read(s, part.number, block)) {
            return fail_stream(s);
        }
        memcpy(block + part.offset, (const unsigned char *)data + done, part.bytes);
        if (!block_write(s, part.number, block)) {
            return fail_stream(s);
        }
        done += part.bytes;
        s->position += (sqlite3_int64)part.bytes;
        if (s->position > s->length) {
            s->length = s->position;
        }
    }
    return (ssize_t)done;
}

/* Parameter 1 is always the stream ID, even in the WHERE clause. */
static int update_stream_length(Store *s) {
    const char *query = "UPDATE streams SET length=?2,revision=revision+1 WHERE id=?1";
    sqlite3_stmt *q = stream_statement(s, &s->put_length, query);
    if (!q) {
        return 0;
    }
    return finish_stream_write(q, sqlite3_bind_int64(q, 2, s->length) == SQLITE_OK);
}

int storage_sync(int fd) {
    Store *s = lookup(fd);
    if (!s) {
        return fsync(fd);
    }
    if (s->broken) {
        errno = EIO;
        return -1;
    }
    if (!s->dirty) {
        return 0;
    }
    if (!rows_flush(s) || !update_stream_length(s) || !sql(s->db, "COMMIT")) {
        sql(s->db, "ROLLBACK");
        return fail_stream(s);
    }
    s->dirty = 0;
    s->committed = s->length;
    s->row_bytes = 0;
    return 0;
}

typedef struct {
    sqlite3_int64 position;
    sqlite3_int64 number;
    unsigned char data[BLOCK];
} BlockReader;

/** Copy from a single stream with a known length. Start with number = -1.
 * Keep the reader local to one read or flush. During a flush the staged
 * blocks remain unchanged until all pending rows have been inserted.
 * On error only complete slices have advanced the reader. Discard it.
 */
static ssize_t read_blocks(Store *s, BlockReader *reader, void *data, size_t bytes) {
    if (reader->position >= s->length) {
        return 0;
    }
    if (bytes > (uint64_t)(s->length - reader->position)) {
        bytes = (size_t)(s->length - reader->position);
    }
    size_t done = 0;
    while (done < bytes) {
        BlockSlice part = block_slice(reader->position, bytes - done);
        if (part.number != reader->number) {
            if (!block_read(s, part.number, reader->data)) {
                return fail_stream(s);
            }
            reader->number = part.number;
        }
        memcpy((unsigned char *)data + done, reader->data + part.offset, part.bytes);
        done += part.bytes;
        reader->position += (sqlite3_int64)part.bytes;
    }
    return (ssize_t)done;
}

ssize_t storage_read(int fd, void *data, size_t bytes) {
    Store *s = lookup(fd);
    if (!s) {
        return read(fd, data, bytes);
    }
    if (s->broken || (!s->dirty && !length_refresh(s))) {
        errno = EIO;
        return -1;
    }
    BlockReader reader;
    reader.position = s->position;
    reader.number = -1;
    ssize_t count = read_blocks(s, &reader, data, bytes);
    s->position = reader.position;
    return count;
}

off_t storage_seek(int fd, off_t offset, int whence) {
    Store *s = lookup(fd);
    if (!s)
        return lseek(fd, offset, whence);
    if (whence == SEEK_END && !s->dirty && !length_refresh(s))
        return -1;
    sqlite3_int64 base = whence == SEEK_SET   ? 0
                         : whence == SEEK_CUR ? s->position
                         : whence == SEEK_END ? s->length
                                              : -1;
    if (base < 0 || offset < -base || (offset > 0 && base > INT64_MAX - offset)) {
        errno = EINVAL;
        return -1;
    }
    s->position = base + offset;
    return (off_t)s->position;
}
int storage_fstat(int fd, struct stat *st) {
    Store *s = lookup(fd);
    if (!s)
        return fstat(fd, st);
    if (!s->dirty && !length_refresh(s))
        return -1;
    memset(st, 0, sizeof(*st));
    st->st_mode = 0100000 | 0600;
    st->st_nlink = 1;
    st->st_uid = getuid();
    st->st_size = (off_t)s->length;
    return 0;
}
static void release_stream_buffers(Store *s) {
    sqlite3_finalize(s->get_block);
    sqlite3_finalize(s->put_block);
    sqlite3_finalize(s->get_length);
    sqlite3_finalize(s->put_length);
    sqlite3_finalize(s->delete_blocks);
    sqlite3_finalize(s->put_header);
    free(s->row_cache);
}
int storage_close(int fd) {
    pthread_mutex_lock(&registry);
    Store **p = &handles;
    while (*p && (*p)->fd != fd) {
        p = &(*p)->next;
    }
    Store *s = *p;
    if (s) {
        *p = s->next;
    }
    pthread_mutex_unlock(&registry);
    if (!s) {
        return close(fd);
    }
    if (s->dirty) {
        sql(s->db, "ROLLBACK");
    }
    release_stream_buffers(s);
    sqlite3_close(s->db);
    free(s);
    return close(fd);
}

/* A failed name binding would otherwise look like a missing stream. The
 * caller keeps the key alive until the statement is finalized. */
static sqlite3_stmt *prepare_named_stream(const Store *s, const char *query, const char *key) {
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(s->db, query, -1, &q, NULL) != SQLITE_OK) {
        return NULL;
    }
    if (sqlite3_bind_text(q, 1, key, -1, SQLITE_STATIC) != SQLITE_OK) {
        sqlite3_finalize(q);
        return NULL;
    }
    return q;
}

static int load_stream(Store *s, const char *key, int flags) {
    const char *query = "SELECT id,length FROM streams WHERE name=?";
    sqlite3_stmt *q = prepare_named_stream(s, query, key);
    if (!q) {
        return 0;
    }
    int rc = sqlite3_step(q);
    if (rc == SQLITE_ROW) {
        s->id = sqlite3_column_int64(q, 0);
        s->length = sqlite3_column_int64(q, 1);
    }
    sqlite3_finalize(q);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        return 0;
    }
    s->kind = row_kind(s);
    if (s->kind < 0) {
        return 0;
    }
    s->committed = s->length;
    if (s->id && s->length) {
        unsigned char boundary[BLOCK];
        if (s->length < 0 || !block_read(s, 0, boundary) ||
            !block_read(s, (s->length - 1) / BLOCK, boundary)) {
            return 0;
        }
    }
    if (s->id && (flags & O_EXCL) && (flags & O_CREAT)) {
        errno = EEXIST;
        return 0;
    }
    return 1;
}
/* vaultctl init supplies only an empty index header on new installs.
 * Never import an existing populated store into structured mode. */
static int empty_vault_index(int fd, const char *path) {
    unsigned char header[8];
    size_t len = strlen(path);
    struct stat st;
    return !fstat(fd, &st) && st.st_size == 8 && len >= 10 &&
           !strcmp(path + len - 10, "/index.dat") && pread(fd, header, 8, 0) == 8 &&
           !memcmp(header, "LNVLT001", 8);
}
/* On success the caller owns the locked source, or -1 for a new stream. */
static int open_import_source(const char *path, int flags, int *original) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return (flags & O_CREAT) && errno == ENOENT;
    }
    struct stat st;
    struct flock lock = {0};
    lock.l_type = F_RDLCK;
    lock.l_whence = SEEK_SET;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || fcntl(fd, F_SETLK, &lock)) {
        close(fd);
        return 0;
    }
    if (storage_version >= 2 && !empty_vault_index(fd, path)) {
        close(fd);
        errno = EINVAL;
        return 0;
    }
    if ((flags & O_EXCL) && (flags & O_CREAT)) {
        close(fd);
        errno = EEXIST;
        return 0;
    }
    *original = fd;
    return 1;
}

/* storage_open owns rollback until the stream is registered. */
static int create_stream(Store *s, const char *key) {
    if (!sql(s->db, "BEGIN IMMEDIATE")) {
        return 0;
    }
    const char *query = "INSERT INTO streams(name) VALUES(?)";
    sqlite3_stmt *q = prepare_named_stream(s, query, key);
    if (!q) {
        return 0;
    }
    int ok = sqlite3_step(q) == SQLITE_DONE;
    sqlite3_finalize(q);
    if (!ok) {
        return 0;
    }
    s->id = sqlite3_last_insert_rowid(s->db);
    s->dirty = 1;
    return 1;
}

static int copy_into_stream(int input, int fd) {
    unsigned char buffer[65536];
    ssize_t n;
    while ((n = read(input, buffer, sizeof(buffer))) > 0) {
        if (storage_write(fd, buffer, (size_t)n) != n) {
            return 0;
        }
    }
    return n == 0;
}

static int is_snapshot_path(const char *path) {
    return strstr(path, ".retaining-") != NULL;
}

/** Open or import a stream for a previously resolved key.
 * @param path Borrowed path used only to check or import an existing file.
 * @param key Result of key_for on path, valid until this call returns.
 * @param flags File access and creation flags from the caller.
 * @return Registered stream or NULL on failure. Close its descriptor with
 * storage_close on all paths. Closing also invalidates the returned pointer.
 */
static Store *open_stream(const char *path, const char *key, int flags) {
    Store *s = calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    s->fd = -1;
    int original = -1;
    if (!connection(&s->db) || !load_stream(s, key, flags)) {
        goto fail;
    }
    if (!s->id && (!open_import_source(path, flags, &original) || !create_stream(s, key))) {
        goto fail;
    }
    s->fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (s->fd < 0) {
        goto fail;
    }
    /* Import uses storage_write. From registration onward storage_close
     * owns rollback, removal from the registry and descriptor cleanup. */
    pthread_mutex_lock(&registry);
    s->next = handles;
    handles = s;
    pthread_mutex_unlock(&registry);
    if (original >= 0) {
        int ok = copy_into_stream(original, s->fd);
        close(original);
        if (!ok) {
            storage_close(s->fd);
            return NULL;
        }
    }
    if (s->dirty && storage_sync(s->fd)) {
        storage_close(s->fd);
        return NULL;
    }
    s->readonly = (flags & O_ACCMODE) == O_RDONLY;
    s->position = flags & O_APPEND ? s->length : 0;
    return s;
fail:
    if (original >= 0) {
        close(original);
    }
    release_stream_buffers(s);
    if (s->db) {
        sql(s->db, "ROLLBACK");
        sqlite3_close(s->db);
    }
    free(s);
    return NULL;
}

int storage_open(const char *path, int flags, mode_t mode) {
    if (owner < 0 || is_snapshot_path(path)) {
        return open(path, flags, mode);
    }
    char key[PATH_MAX];
    if (!key_for(path, key)) {
        errno = EINVAL;
        return -1;
    }
    Store *s = open_stream(path, key, flags);
    return s ? s->fd : -1;
}

int storage_stat(const char *path, struct stat *st) {
    if (owner < 0)
        return stat(path, st);
    int fd = storage_open(path, O_RDONLY, 0);
    if (fd < 0)
        return -1;
    int rc = storage_fstat(fd, st);
    storage_close(fd);
    return rc;
}
int storage_probe(const char *path, void *out, size_t n) {
    int fd = storage_open(path, O_RDONLY, 0);
    if (fd < 0)
        return 0;
    int ok = storage_read(fd, out, n) == (ssize_t)n;
    storage_close(fd);
    return ok;
}

int storage_signature(int fd, unsigned char digest[32]) {
    Store *s = lookup(fd);
    if (!s || s->dirty) {
        return 0;
    }
    const char *query =
        "SELECT uuid,name,length,revision FROM storage_meta,streams WHERE streams.id=?";
    sqlite3_stmt *q = prepare_record_stream(s, query);
    if (!q) {
        return -1;
    }
    int ok = sqlite3_step(q) == SQLITE_ROW;
    EVP_MD_CTX *h = EVP_MD_CTX_new();
    if (!h) {
        ok = 0;
    }
    if (ok) {
        ok = EVP_DigestInit_ex(h, EVP_sha256(), NULL);
    }
    for (int i = 0; ok && i < 4; i++) {
        const void *v = sqlite3_column_blob(q, i);
        int n = sqlite3_column_bytes(q, i);
        ok = EVP_DigestUpdate(h, v, (size_t)n);
    }
    unsigned n = 0;
    if (ok) {
        ok = EVP_DigestFinal_ex(h, digest, &n) && n == 32;
    }
    EVP_MD_CTX_free(h);
    sqlite3_finalize(q);
    return ok ? 1 : -1;
}

/** Discard the current stream's blocks inside the caller's transaction.
 * Replacement removes old data before copying. Structured flush removes
 * staging blocks only after every normalized row has been written.
 */
static int delete_stream_blocks(Store *s) {
    sqlite3_stmt *q = stream_statement(s, &s->delete_blocks, "DELETE FROM blocks WHERE stream=?");
    return q && finish_stream_write(q, 1);
}

/** Execute one DELETE with the stream ID as its only parameter.
 * A false result requires rollback by the transaction owner. */
static int delete_stream_rows(Store *s, const char *query) {
    sqlite3_stmt *q = prepare_record_stream(s, query);
    int ok = q && sqlite3_step(q) == SQLITE_DONE;
    sqlite3_finalize(q);
    return ok;
}

/** Only the table identifier comes from the fixed record catalog. Remove
 * domain rows (and their children) before deleting the stream header. */
static int delete_stream_records(Store *s) {
    char query[96];
    int n = snprintf(query, sizeof(query), "DELETE FROM %s WHERE stream=?",
                     record_kinds[s->kind].table);
    if (n < 0 || (size_t)n >= sizeof(query)) {
        return 0;
    }
    return delete_stream_rows(s, query) &&
           delete_stream_rows(s, "DELETE FROM record_streams WHERE stream=?");
}

/** Replace a freshly opened stream in a single write transaction.
 * @param s Registered, writable destination.
 * @param input Snapshot descriptor positioned at the first byte.
 * @return Nonzero after commit. The caller closes both descriptors even
 * on failure so storage_close rolls back any outstanding transaction.
 */
static int replace_stream(Store *s, int input) {
    if (!sql(s->db, "BEGIN IMMEDIATE")) {
        return 0;
    }
    s->dirty = 1;
    if (!delete_stream_blocks(s) || (s->kind && !delete_stream_records(s))) {
        return 0;
    }
    s->kind = 0;
    s->row_bytes = 0;
    s->committed = s->length = s->position = 0;
    return copy_into_stream(input, s->fd) && storage_sync(s->fd) == 0;
}

int storage_rename(const char *from, const char *to) {
    if (owner < 0) {
        return rename(from, to);
    }
    /* A physical snapshot is a valid source, but has no destination Store. */
    if (is_snapshot_path(to)) {
        errno = EINVAL;
        return -1;
    }
    char key[PATH_MAX];
    if (!key_for(to, key)) {
        return -1;
    }
    int input = open(from, O_RDONLY | O_NOFOLLOW);
    if (input < 0) {
        return -1;
    }
    Store *s = open_stream(to, key, O_RDWR | O_CREAT);
    if (!s) {
        close(input);
        return -1;
    }
    int ok = replace_stream(s, input);
    close(input);
    storage_close(s->fd);
    if (ok) {
        unlink(from);
    }
    return ok ? 0 : -1;
}

static int register_stream_header(Store *s, int kind, const unsigned char magic[8]) {
    const char *query = "INSERT INTO record_streams VALUES(?,?,?) "
                        "ON CONFLICT(stream) DO UPDATE SET magic=excluded.magic";
    sqlite3_stmt *q = stream_statement(s, &s->put_header, query);
    if (!q) {
        return 0;
    }
    int bound = sqlite3_bind_int(q, 2, kind) == SQLITE_OK &&
                sqlite3_bind_blob(q, 3, magic, 8, SQLITE_STATIC) == SQLITE_OK;
    if (!finish_stream_write(q, bound)) {
        return 0;
    }
    s->kind = kind;
    return 1;
}

/** Decode the uncommitted suffix without moving the caller's file position.
 * The caller owns the ROW_MAX scratch buffer and rolls back on any failure.
 */
static int insert_pending_rows(Store *s, BlockReader *reader, unsigned char *row) {
    size_t head = s->kind == 15 ? 32 : 128;
    reader->position = s->committed < 8 ? 8 : s->committed;
    while (reader->position < s->length) {
        sqlite3_int64 at = reader->position;
        if (read_blocks(s, reader, row, head) != (ssize_t)head) {
            return 0;
        }
        size_t n = row_size((unsigned)s->kind, row);
        if (n < head || n > ROW_MAX || n > (uint64_t)(s->length - at)) {
            return 0;
        }
        if (n > head && read_blocks(s, reader, row + head, n - head) != (ssize_t)(n - head)) {
            return 0;
        }
        if (!row_insert(s, at, row, n)) {
            return 0;
        }
    }
    return 1;
}

static int rows_flush(Store *s) {
    if (storage_version < 2 || s->length < 8) {
        return 1;
    }
    BlockReader reader;
    reader.position = 0;
    reader.number = -1;
    unsigned char magic[8];
    if (read_blocks(s, &reader, magic, 8) != 8) {
        return 0;
    }
    int kind = stream_kind(magic, storage_version);
    if (!kind) {
        return !s->kind;
    }
    if (!register_stream_header(s, kind, magic)) {
        return 0;
    }
    unsigned char *r = malloc(ROW_MAX);
    if (!r) {
        return 0;
    }
    int ok = insert_pending_rows(s, &reader, r);
    free(r);
    s->row_bytes = 0;
    return ok && delete_stream_blocks(s);
}
void storage_shutdown(void) {
    while (handles)
        storage_close(handles->fd);
    if (owner >= 0) {
        sqlite3 *db = NULL;
        if (connection(&db))
            sqlite3_wal_checkpoint_v2(db, NULL, SQLITE_CHECKPOINT_TRUNCATE, NULL, NULL);
        if (db)
            sqlite3_close(db);
        close(owner);
        owner = -1;
    }
    database[0] = directory[0] = 0;
}
