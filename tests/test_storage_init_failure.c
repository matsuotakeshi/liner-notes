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

static void idle_statements(sqlite3 *db) {
    for (sqlite3_stmt *q = sqlite3_next_stmt(db, NULL); q; q = sqlite3_next_stmt(db, q)) {
        assert(!sqlite3_stmt_busy(q));
    }
}

/* Use a sparse fixture to exercise 64-bit keys without a multi-terabyte file. */
static void cached_block_queries(void) {
    Store s = {.id = INT64_C(4294967297)};
    const sqlite3_int64 wide = INT64_C(4294967296);
    unsigned char block[BLOCK] = {1};
    unsigned char copy[BLOCK];
    assert(sqlite3_open(":memory:", &s.db) == SQLITE_OK);
    assert(!length_refresh(&s));
    assert(!block_read(&s, 0, copy) && !block_write(&s, 0, block));
    assert(!sqlite3_next_stmt(s.db, NULL));
    assert(sql(s.db, "CREATE TABLE streams(id INTEGER PRIMARY KEY,length INTEGER);"
                     "CREATE TABLE blocks(stream INTEGER,number INTEGER,value BLOB,"
                     "PRIMARY KEY(stream,number));"
                     "INSERT INTO streams VALUES(1,7),(4294967297,4097);"
                     "INSERT INTO blocks VALUES(1,0,zeroblob(4096))"));
    assert(length_refresh(&s) && s.length == BLOCK + 1);
    assert(!block_read(&s, 0, copy));
    assert(!block_read(&s, 1, copy));
    memset(copy, 0xff, BLOCK);
    assert(block_read(&s, 2, copy));
    static const unsigned char zero[BLOCK];
    assert(!memcmp(copy, zero, BLOCK));
    assert(block_write(&s, 0, block));
    block[0] = 2;
    assert(block_write(&s, wide, block));
    assert(block_read(&s, 0, copy) && copy[0] == 1);
    assert(block_read(&s, wide, copy) && !memcmp(copy, block, BLOCK));
    idle_statements(s.db);

    assert(sql(s.db, "BEGIN;UPDATE blocks SET value=x'01' WHERE stream=4294967297;"
                     "DELETE FROM streams WHERE id=4294967297"));
    assert(!length_refresh(&s) && s.length == BLOCK + 1);
    assert(!block_read(&s, wide, copy));
    idle_statements(s.db);
    assert(sql(s.db, "ROLLBACK;UPDATE streams SET length=8192 WHERE id=4294967297"));
    assert(length_refresh(&s) && s.length == 2 * BLOCK);
    assert(block_read(&s, wide, copy) && !memcmp(copy, block, BLOCK));
    /* Deletion must affect only this stream, even on repeated use. */
    assert(sql(s.db, "BEGIN"));
    assert(delete_stream_blocks(&s));
    assert(!block_read(&s, 0, copy));
    assert(sql(s.db, "ROLLBACK"));
    assert(block_read(&s, 0, copy) && copy[0] == 1);
    assert(sql(s.db, "CREATE TEMP TRIGGER retain BEFORE DELETE ON blocks "
                     "BEGIN SELECT RAISE(ABORT,'retain'); END"));
    assert(!delete_stream_blocks(&s));
    idle_statements(s.db);
    assert(sql(s.db, "DROP TRIGGER retain"));
    assert(delete_stream_blocks(&s));
    assert(!block_read(&s, 0, copy));
    s.id = 1;
    assert(block_read(&s, 0, copy) && !memcmp(copy, zero, BLOCK));
    release_stream_buffers(&s);
    assert(!sqlite3_next_stmt(s.db, NULL));
    assert(sqlite3_close(s.db) == SQLITE_OK);
}

/* Check key lookup and creation without depending on OS filename limits. */
static void stream_names(void) {
    sqlite3 *db = NULL;
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    assert(sql(db, "CREATE TABLE streams(id INTEGER PRIMARY KEY,name TEXT UNIQUE NOT NULL,"
                   "length INTEGER NOT NULL DEFAULT 0);"
                   "INSERT INTO streams VALUES(4294967296,'seed',0)"));
    char key[513];
    memset(key, 'k', sizeof(key) - 1);
    key[sizeof(key) - 1] = 0;
    Store created = {.db = db};
    assert(load_stream(&created, key, 0) && !created.id);
    assert(create_stream(&created, key) && created.dirty);
    assert(created.id == INT64_C(4294967297));
    assert(sql(db, "COMMIT"));

    Store found = {.db = db};
    int limit = sqlite3_limit(db, SQLITE_LIMIT_LENGTH, 256);
    assert(limit > (int)sizeof(key));
    assert(!load_stream(&found, key, O_RDONLY));
    key[0] = 'x';
    assert(!create_stream(&found, key) && !found.id && !found.dirty);
    assert(sql(db, "ROLLBACK"));
    assert(!sqlite3_next_stmt(db, NULL));
    key[0] = 'k';
    sqlite3_limit(db, SQLITE_LIMIT_LENGTH, limit);
    assert(load_stream(&found, key, O_RDONLY) && found.id == created.id);
    assert(!load_stream(&found, key, O_CREAT | O_EXCL) && errno == EEXIST);
    assert(!sqlite3_next_stmt(db, NULL));
    assert(sqlite3_close(db) == SQLITE_OK);
}

/* Opening a stream checks both ends, even if the tail is only one byte.
 * Use a fresh handle so neither reads nor failures leak between opens. */
static void expect_boundary(sqlite3 *db, int valid) {
    Store s = {.db = db};
    assert(load_stream(&s, "edge", O_RDONLY) == valid);
    assert(s.id == INT64_C(4294967297) && s.position == 0);
    idle_statements(db);
    release_stream_buffers(&s);
    assert(!sqlite3_next_stmt(db, NULL));
}

static void stream_boundaries(void) {
    sqlite3 *db = NULL;
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    assert(sql(db, "CREATE TABLE streams(id INTEGER PRIMARY KEY,name TEXT,length INTEGER);"
                   "CREATE TABLE blocks(stream INTEGER,number INTEGER,value BLOB);"
                   "INSERT INTO streams VALUES(4294967297,'edge',0)"));
    expect_boundary(db, 1);
    assert(sql(db, "UPDATE streams SET length=-1"));
    expect_boundary(db, 0);
    assert(sql(db, "UPDATE streams SET length=1"));
    expect_boundary(db, 0);
    assert(sql(db, "INSERT INTO blocks VALUES(4294967297,0,zeroblob(4096))"));
    expect_boundary(db, 1);
    assert(sql(db, "UPDATE streams SET length=4096"));
    expect_boundary(db, 1);
    assert(sql(db, "UPDATE streams SET length=4097"));
    expect_boundary(db, 0);
    assert(sql(db, "INSERT INTO blocks VALUES(4294967297,1,zeroblob(4095))"));
    expect_boundary(db, 0);
    assert(sql(db, "UPDATE blocks SET value=zeroblob(4096) WHERE number=1"));
    expect_boundary(db, 1);
    assert(sql(db, "UPDATE streams SET length=8192"));
    expect_boundary(db, 1);
    assert(sql(db, "DELETE FROM blocks WHERE number=0"));
    expect_boundary(db, 0);
    assert(sqlite3_close(db) == SQLITE_OK);
}

/* Exercise a partial first block, a whole middle block and a growing tail. */
static void overwrite_blocks(int fd, unsigned char *expected) {
    unsigned char patch[BLOCK + 6];
    for (size_t i = 0; i < sizeof(patch); i++) {
        patch[i] = (unsigned char)(i * 23 + 1);
    }
    memset(expected, 0x5a, 2 * BLOCK + 1);
    assert(storage_write(fd, expected, 2 * BLOCK + 1) == 2 * BLOCK + 1);
    assert(!storage_sync(fd));
    assert(storage_seek(fd, BLOCK - 3, SEEK_SET) == BLOCK - 3);
    assert(storage_write(fd, patch, sizeof(patch)) == (ssize_t)sizeof(patch));
    memcpy(expected + BLOCK - 3, patch, sizeof(patch));
    memset(patch, 0, sizeof(patch));
    assert(storage_seek(fd, 0, SEEK_CUR) == 2 * BLOCK + 3);
    assert(!storage_sync(fd));
    assert(storage_seek(fd, 0, SEEK_END) == 2 * BLOCK + 3);
    assert(storage_seek(fd, BLOCK - 2, SEEK_SET) == BLOCK - 2);
    assert(storage_read(fd, patch, sizeof(patch)) == (ssize_t)sizeof(patch) - 1);
    assert(!memcmp(patch, expected + BLOCK - 2, sizeof(patch) - 1));
    assert(storage_read(fd, patch, 1) == 0);

    Store *s = lookup(fd);
    assert(sql(s->db, "CREATE TEMP TRIGGER stop_block BEFORE INSERT ON blocks "
                      "WHEN NEW.number=1 BEGIN SELECT RAISE(ABORT,'second block'); END"));
    assert(storage_seek(fd, BLOCK - 1, SEEK_SET) == BLOCK - 1);
    assert(storage_write(fd, "XY", 2) < 0 && errno == EIO);
    assert(s->position == BLOCK && s->dirty && s->broken);
    idle_statements(s->db);
    assert(storage_sync(fd) < 0 && errno == EIO);
    assert(storage_read(fd, patch, 1) < 0 && errno == EIO);
}

static sqlite3_int64 stream_revision(Store *s) {
    sqlite3_stmt *q = NULL;
    assert(sqlite3_prepare_v2(s->db, "SELECT revision FROM streams WHERE id=?", -1, &q, NULL) ==
           SQLITE_OK);
    assert(sqlite3_bind_int64(q, 1, s->id) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW);
    sqlite3_int64 revision = sqlite3_column_int64(q, 0);
    assert(sqlite3_finalize(q) == SQLITE_OK);
    return revision;
}

/* Missing metadata must invalidate a checkpoint, not select the file fallback.
 * Change only the disposable database and restore the row before testing sync. */
static void verify_revision_recovery(int fd, const unsigned char expected[32]) {
    Store *s = lookup(fd);
    unsigned char digest[32];
    assert(s && !s->dirty && sqlite3_get_autocommit(s->db));
    DbCheckpointSignature before = db_checkpoint_signature(&fd, 1);
    assert(before.valid);
    assert(sql(s->db, "BEGIN;DELETE FROM storage_meta WHERE id=1"));
    assert(sqlite3_changes(s->db) == 1);
    assert(storage_signature(fd, digest) == -1);
    assert(!db_checkpoint_signature(&fd, 1).valid);
    idle_statements(s->db);
    assert(sql(s->db, "ROLLBACK"));
    assert(storage_signature(fd, digest) == 1 && !memcmp(expected, digest, sizeof(digest)));
    DbCheckpointSignature after = db_checkpoint_signature(&fd, 1);
    assert(after.valid && !memcmp(before.digest, after.digest, sizeof(before.digest)));
}

static void reject_sync_update(int fd, unsigned char digest[32]) {
    Store *s = lookup(fd);
    assert(s && !s->dirty);
    sqlite3_int64 before = stream_revision(s);
    assert(storage_write(fd, "a", 1) == 1 && !storage_sync(fd));
    assert(storage_write(fd, "bc", 2) == 2 && !storage_sync(fd));
    assert(!storage_sync(fd) && stream_revision(s) == before + 2);
    assert(s->committed == 3 && storage_signature(fd, digest) == 1);
    verify_revision_recovery(fd, digest);

    /* Block writes succeed. Reject the metadata change that would publish them. */
    assert(sql(s->db, "CREATE TEMP TRIGGER reject_length BEFORE UPDATE ON streams "
                      "BEGIN SELECT RAISE(ABORT,'length'); END"));
    assert(storage_write(fd, "def", 3) == 3);
    unsigned char pending[32];
    assert(storage_signature(fd, pending) == 0);
    assert(storage_sync(fd) < 0 && errno == EIO);
    assert(s->broken && s->dirty && s->committed == 3);
    assert(sqlite3_get_autocommit(s->db) && stream_revision(s) == before + 2);
    assert(storage_sync(fd) < 0 && errno == EIO);
    idle_statements(s->db);
}

/* Both board headers belong to the same record kind. The second sync must
 * use the new bytes, and a rejected third sync must not replace them. */
static void reject_header_update(int fd) {
    Store *s = lookup(fd);
    assert(s && !s->kind && !s->dirty);
    sqlite3_int64 before = stream_revision(s);
    const char *headers[] = {"RTBOARD4", "RTBOARD5"};
    for (unsigned i = 0; i < 2; i++) {
        assert(storage_seek(fd, 0, SEEK_SET) == 0);
        assert(storage_write(fd, headers[i], 8) == 8);
        assert(!storage_sync(fd) && s->kind == 1);
        assert(storage_seek(fd, 0, SEEK_SET) == 0);
        char actual[8];
        assert(storage_read(fd, actual, sizeof(actual)) == 8);
        assert(!memcmp(actual, headers[i], sizeof(actual)));
        idle_statements(s->db);
    }
    assert(sql(s->db, "CREATE TEMP TRIGGER reject_header BEFORE UPDATE ON record_streams "
                      "BEGIN SELECT RAISE(ABORT,'retain header'); END"));
    assert(storage_seek(fd, 0, SEEK_SET) == 0);
    assert(storage_write(fd, headers[0], 8) == 8);
    assert(storage_sync(fd) < 0 && errno == EIO && s->broken);
    assert(sqlite3_get_autocommit(s->db) && stream_revision(s) == before + 2);
    idle_statements(s->db);
}

static void verify_block_rollback(const char *path) {
    unsigned char expected[2 * BLOCK + 3];
    unsigned char copy[sizeof(expected)];
    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    overwrite_blocks(fd, expected);
    assert(!storage_close(fd));
    assert(storage_probe(path, copy, sizeof(copy)));
    assert(!memcmp(copy, expected, sizeof(copy)));
    puts("PASS: cross-block overwrite, short final read and rollback on the second block");
}

static void verify_sync_rollback(const char *path) {
    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    unsigned char before[32], after[32];
    reject_sync_update(fd, before);
    assert(!storage_close(fd));
    fd = storage_open(path, O_RDONLY, 0);
    assert(fd >= 0);
    char copy[4];
    assert(storage_read(fd, copy, sizeof(copy)) == 3 && !memcmp(copy, "abc", 3));
    assert(storage_signature(fd, after) == 1 && !memcmp(before, after, sizeof(before)));
    assert(!storage_close(fd));
    puts("PASS: repeated sync, clean revision and metadata update rollback on reopen");
}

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

/* A header is exactly eight bytes, including the final byte. */
static void check_stream_magic(const char *magic, int first_version, int kind) {
    unsigned char bytes[8];
    memcpy(bytes, magic, sizeof(bytes));
    for (int version = 2; version <= 5; version++) {
        assert(stream_kind(bytes, version) == (version >= first_version ? kind : 0));
        for (size_t i = 0; i < sizeof(bytes); i++) {
            bytes[i] = 0;
            assert(stream_kind(bytes, version) == 0);
            bytes[i] = (unsigned char)magic[i];
        }
    }
}

/* Exercise version gates on a current schema without creating legacy databases. */
static void structured_headers(const char *database_path) {
    static const struct {
        const char *magic;
        int version;
        int kind;
    } cases[] = {
        {"RTBOARD4", 2, 1},  {"RTBOARD5", 2, 1},  {"LNMAIL01", 2, 2},  {"RTMEMB01", 2, 3},
        {"LNPROF01", 3, 4},  {"LNBACC01", 3, 5},  {"LNDOWN01", 3, 6},  {"LNUSER01", 3, 7},
        {"LNCHAT01", 3, 8},  {"LNACTV01", 3, 9},  {"LNBDP001", 3, 10}, {"LNCAT001", 3, 11},
        {"LNSIG001", 3, 12}, {"LNBMOV01", 3, 13}, {"LNULOCK1", 3, 14}, {"RTMOD001", 3, 15},
        {"RTEXTRA1", 3, 16}, {"LNVLT001", 5, 17}, {"LNVLT002", 5, 0},
    };
    int current = storage_version;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        check_stream_magic(cases[i].magic, cases[i].version, cases[i].kind);
        for (int v = cases[i].version - 1; v <= cases[i].version; v++) {
            char path[PATH_MAX];
            int n = snprintf(path, sizeof(path), "%s-header-%zu-%d", database_path, i, v);
            assert(n > 0 && n < (int)sizeof(path));
            int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
            assert(fd >= 0 && storage_write(fd, cases[i].magic, 8) == 8);
            assert(storage_seek(fd, 3, SEEK_SET) == 3);
            storage_version = v;
            assert(!storage_sync(fd));
            storage_version = current;
            assert(lookup(fd)->kind == (v == cases[i].version ? cases[i].kind : 0));
            assert(storage_seek(fd, 0, SEEK_CUR) == 3);
            assert(!storage_close(fd));
            char header[8];
            assert(storage_probe(path, header, 8) && !memcmp(header, cases[i].magic, 8));
        }
    }
}

/* The eight-byte magic makes one 32-byte event straddle each block boundary.
 * Read back distinct events after a failed append and a successful retry. */
static void verify_event_batch(const char *database_path) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s-batch", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    unsigned char data[8 + 258 * 32] = "RTMOD001";
    for (unsigned i = 0; i < 258; i++) {
        unsigned char *row = data + 8 + i * 32;
        row[0] = 1;
        record_put32(row + 4, i + 1);
        record_put32(row + 28, event_sum(row, 32));
    }

    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    size_t first = 8 + 130 * 32;
    size_t rest = sizeof(data) - first;
    assert(fd >= 0 && storage_write(fd, data, first) == (ssize_t)first);
    assert(storage_seek(fd, 19, SEEK_SET) == 19);
    assert(!storage_sync(fd) && storage_seek(fd, 0, SEEK_CUR) == 19);
    assert(storage_seek(fd, 0, SEEK_END) == (off_t)first);
    assert(storage_write(fd, data + first, rest) == (ssize_t)rest);
    Store *s = lookup(fd);
    sqlite3_stmt *drop = NULL;
    const char *query = "DELETE FROM blocks WHERE stream=? AND number=2";
    assert(s && sqlite3_prepare_v2(s->db, query, -1, &drop, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(drop, 1, s->id) == SQLITE_OK);
    assert(sqlite3_step(drop) == SQLITE_DONE && sqlite3_changes(s->db) == 1);
    assert(sqlite3_finalize(drop) == SQLITE_OK);
    assert(storage_sync(fd) == -1 && errno == EIO);
    assert(s->broken && s->position == (sqlite3_int64)sizeof(data));
    assert(sqlite3_get_autocommit(s->db));
    idle_statements(s->db);
    assert(!storage_close(fd));

    fd = storage_open(path, O_RDWR, 0);
    unsigned char copy[sizeof(data)];
    assert(fd >= 0 && storage_read(fd, copy, sizeof(copy)) == (ssize_t)first);
    assert(!memcmp(copy, data, first));
    assert(storage_write(fd, data + first, rest) == (ssize_t)rest);
    assert(!storage_sync(fd) && !storage_close(fd));
    assert(storage_probe(path, copy, sizeof(copy)) && !memcmp(copy, data, sizeof(copy)));
}

/* A late constraint failure must roll back earlier inserts. Alternate text,
 * flags and context so reusing a binding is visible on the successful retry. */
static void reject_event_batch(const char *database_path) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s-reject-batch", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    unsigned char data[8 + 9 * 512] = "RTEXTRA1";
    for (unsigned i = 0; i < 9; i++) {
        unsigned char *row = data + 8 + i * 512;
        row[0] = 1;
        row[1] = (unsigned char)(i % 2);
        record_put32(row + 4, i + 1);
        record_put32(row + 16, i % 3);
        memset(row + 20, 'a' + (int)i, i % 3);
        record_put32(row + 348, 100 + i);
        record_put32(row + 508, event_sum(row, 512));
    }
    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && storage_write(fd, data, 520) == 520 && !storage_sync(fd));
    Store *s = lookup(fd);
    assert(s && sql(s->db, "CREATE TEMP TRIGGER stop_event BEFORE INSERT ON content_events "
                           "WHEN NEW.offset=4104 BEGIN SELECT RAISE(ABORT,'last event'); END"));
    assert(storage_write(fd, data + 520, 4096) == 4096);
    assert(storage_sync(fd) < 0 && errno == EIO);
    assert(s->broken && sqlite3_get_autocommit(s->db));
    idle_statements(s->db);
    assert(!storage_close(fd));

    unsigned char copy[sizeof(data)];
    fd = storage_open(path, O_RDWR, 0);
    assert(fd >= 0 && storage_read(fd, copy, sizeof(copy)) == 520);
    assert(!memcmp(copy, data, 520));
    assert(storage_write(fd, data + 520, 4096) == 4096);
    assert(!storage_sync(fd) && !storage_close(fd));
    assert(storage_probe(path, copy, sizeof(copy)) && !memcmp(copy, data, sizeof(data)));
}

/* Install the trigger on the writer's connection only. Reopen after a failed
 * flush and verify that none of its parent rows became visible. */
static int reject_batch(int fd, const char *path, const unsigned char *data, size_t bytes,
                        const char *trigger) {
    Store *s = lookup(fd);
    assert(s && sql(s->db, trigger));
    assert(storage_write(fd, data, bytes) == (ssize_t)bytes);
    assert(storage_sync(fd) < 0 && errno == EIO);
    assert(s->broken && sqlite3_get_autocommit(s->db));
    idle_statements(s->db);
    assert(!storage_close(fd));
    fd = storage_open(path, O_RDWR, 0);
    assert(fd >= 0 && !storage_seek(fd, 0, SEEK_END));
    return fd;
}

static void verify_group_batch(const char *database_path) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s-batch-groups", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    unsigned char data[8 + 4 * 128] = "RTMEMB01";
    /* L and V share a layout. Only L and G have group masks. */
    for (unsigned i = 0; i < 4; i++) {
        unsigned char *row = data + 8 + 128 * i;
        row[0] = (unsigned char)"LVGg"[i];
        record_put32(row + 4, 7);
        if (i == 0) {
            record_put32(row + 12, 0x80000001u);
        } else if (i == 2) {
            record_put32(row + 8, 1);
            record_put32(row + 16, 0x80000000u);
            record_put32(row + 20, 8);
        }
        record_put32(row + 124, event_sum(row, 128));
    }
    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    fd = reject_batch(fd, path, data, sizeof(data),
                      "CREATE TEMP TRIGGER stop_group BEFORE INSERT ON member_event_groups "
                      "WHEN NEW.group_id=96 BEGIN SELECT RAISE(ABORT,'group 96'); END");
    assert(storage_write(fd, data, sizeof(data)) == (ssize_t)sizeof(data));
    assert(!storage_sync(fd) && !storage_close(fd));
    unsigned char copy[sizeof(data)];
    assert(storage_probe(path, copy, sizeof(copy)) && !memcmp(copy, data, sizeof(data)));
}

/* Changing payload and attachment lengths must not retain earlier bindings. */
static void verify_mail_batch(const char *database_path) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s-batch-mail", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    unsigned char data[1024] = "LNMAIL01";
    size_t used = 8;
    const unsigned counts[] = {2, 0, 1, 3, 0};
    for (unsigned i = 0; i < sizeof(counts) / sizeof(*counts); i++) {
        unsigned count = counts[i];
        unsigned char *row = data + used;
        size_t bytes = 128 + i + 4 * count;
        assert(used + bytes <= sizeof(data));
        row[0] = count > 1 ? 'u' : count ? 't' : 's';
        row[2] = count > 1 ? (unsigned char)count : 0;
        record_put32(row + 8, 20 + i);
        record_put32(row + 12, 1);
        record_put32(row + 16, 2);
        record_put32(row + 28, 1);
        record_put32(row + 32, i);
        row[44] = (unsigned char)('A' + i);
        memset(row + 124, 'a' + (int)i, i);
        for (unsigned j = 0; j < count; j++) {
            record_put32(row + 124 + i + 4 * j, 10 * (i + 1) + j);
        }
        record_put32(row + bytes - 4, event_sum(row, bytes));
        used += bytes;
    }
    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    fd = reject_batch(fd, path, data, used,
                      "CREATE TEMP TRIGGER stop_child BEFORE INSERT ON mail_attachments "
                      "WHEN NEW.ordinal=2 BEGIN SELECT RAISE(ABORT,'third attachment'); END");
    fd = reject_batch(fd, path, data, used,
                      "CREATE TEMP TRIGGER stop_format BEFORE INSERT ON mail_format "
                      "WHEN NEW.offset>500 BEGIN SELECT RAISE(ABORT,'last format'); END");
    /* An AFTER trigger silently drops an attachment from a later message.
     * Only the in-transaction readback should detect the mismatch. */
    fd = reject_batch(fd, path, data, used,
                      "CREATE TEMP TRIGGER lose_child AFTER INSERT ON mail_attachments "
                      "WHEN NEW.ordinal=2 BEGIN DELETE FROM mail_attachments "
                      "WHERE stream=NEW.stream AND offset=NEW.offset AND ordinal=2; END");
    assert(fd >= 0 && storage_write(fd, data, used) == (ssize_t)used);
    assert(!storage_sync(fd) && !storage_close(fd));
    unsigned char copy[sizeof(data)];
    assert(storage_probe(path, copy, used) && !memcmp(copy, data, used));
}

static void verify_pending_rows(const char *database_path) {
    static const struct {
        const char *magic;
        size_t bytes;
    } samples[] = {{"RTMOD001", 32}, {"RTEXTRA1", 512}, {"LNPROF01", 4096}};
    for (size_t i = 0; i < 3; i++) {
        char path[PATH_MAX];
        int n = snprintf(path, sizeof(path), "%s-event-%zu", database_path, i);
        assert(n > 0 && n < (int)sizeof(path));
        int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
        assert(fd >= 0 && storage_write(fd, samples[i].magic, 8) == 8);
        unsigned char row[4096] = {1};
        size_t bytes = samples[i].bytes;
        record_put32(row + bytes - 4, event_sum(row, bytes));
        assert(storage_write(fd, row, bytes) == (ssize_t)bytes);
        assert(!storage_sync(fd));
        for (int k = 0; k < 2; k++) {
            assert(storage_write(fd, row, bytes) == (ssize_t)bytes);
        }
        assert(!storage_sync(fd));
        assert(storage_write(fd, row, bytes) == (ssize_t)bytes);
        assert(storage_write(fd, row, bytes - 1) == (ssize_t)bytes - 1);
        assert(storage_sync(fd) < 0);
        storage_close(fd);
        fd = storage_open(path, O_RDONLY, 0);
        assert(fd >= 0 && storage_seek(fd, 8, SEEK_SET) == 8);
        unsigned char copy[4096];
        for (int k = 0; k < 3; k++) {
            assert(storage_read(fd, copy, bytes) == (ssize_t)bytes);
            assert(!memcmp(copy, row, bytes));
        }
        assert(storage_read(fd, copy, 1) == 0);
        assert(!storage_close(fd));
    }
}

/* A retention snapshot has a physical descriptor even with SQLite enabled.
 * It can supply a replacement but cannot be a destination stream. */
static void reject_snapshot_target(const char *database_path) {
    char source[PATH_MAX], target[PATH_MAX];
    int n = snprintf(source, sizeof(source), "%s.retaining-source", database_path);
    assert(n > 0 && n < (int)sizeof(source));
    n = snprintf(target, sizeof(target), "%s.retaining-target", database_path);
    assert(n > 0 && n < (int)sizeof(target));

    int fd = storage_open(source, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && !lookup(fd));
    assert(storage_write(fd, "new", 3) == 3 && !storage_close(fd));
    assert(storage_rename(source, target) < 0 && errno == EINVAL);
    assert(access(target, F_OK) < 0 && errno == ENOENT);

    fd = storage_open(target, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && !lookup(fd));
    assert(storage_write(fd, "old", 3) == 3 && !storage_close(fd));
    assert(storage_rename(source, target) < 0 && errno == EINVAL);
    char copy[3];
    assert(storage_probe(target, copy, sizeof(copy)) && !memcmp(copy, "old", 3));
    assert(storage_probe(source, copy, sizeof(copy)) && !memcmp(copy, "new", 3));
    assert(!unlink(source) && !unlink(target));
}

/* Reject header deletion after removal of the old event. The same
 * physical replacement must remain available for a successful retry. */
static void replace_structured_stream(const char *database_path) {
    char target[PATH_MAX], source[PATH_MAX];
    int n = snprintf(target, sizeof(target), "%s-replace", database_path);
    assert(n > 0 && n < (int)sizeof(target));
    n = snprintf(source, sizeof(source), "%s.retaining-test", target);
    assert(n > 0 && n < (int)sizeof(source));

    unsigned char before[40] = "RTMOD001";
    before[8] = 1;
    record_put32(before + 36, event_sum(before + 8, 32));
    int fd = storage_open(target, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && storage_write(fd, before, sizeof(before)) == (ssize_t)sizeof(before));
    assert(!storage_sync(fd) && lookup(fd)->kind == 15);
    assert(!storage_close(fd));

    unsigned char after[40] = "RTMOD001";
    after[8] = 2;
    record_put32(after + 36, event_sum(after + 8, 32));
    int input = open(source, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(input >= 0 && write(input, after, sizeof(after)) == (ssize_t)sizeof(after));
    assert(!close(input));

    sqlite3 *db = NULL;
    assert(connection(&db));
    assert(sql(db, "CREATE TRIGGER retain_stream BEFORE DELETE ON record_streams "
                   "WHEN OLD.kind=15 AND NOT EXISTS "
                   "(SELECT 1 FROM moderation_events WHERE stream=OLD.stream) "
                   "BEGIN SELECT RAISE(ABORT,'retain header'); END"));
    assert(storage_rename(source, target) < 0);
    unsigned char copy[40];
    assert(storage_probe(target, copy, sizeof(copy)) && !memcmp(copy, before, sizeof(copy)));
    assert(storage_probe(source, copy, sizeof(copy)) && !memcmp(copy, after, sizeof(copy)));
    assert(sql(db, "DROP TRIGGER retain_stream"));
    assert(!sqlite3_close(db));

    assert(!storage_rename(source, target));
    assert(access(source, F_OK) < 0 && errno == ENOENT);
    assert(storage_probe(target, copy, sizeof(copy)) && !memcmp(copy, after, sizeof(copy)));
}

/* Inspection must not consume the header before the subsequent copy. */
static void empty_index_headers(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && !empty_vault_index(fd, path));
    assert(write(fd, "LNVLT00", 7) == 7 && !empty_vault_index(fd, path));
    assert(write(fd, "2", 1) == 1 && !empty_vault_index(fd, path));
    assert(lseek(fd, 7, SEEK_SET) == 7 && write(fd, "1", 1) == 1);
    assert(lseek(fd, 0, SEEK_SET) == 0);
    assert(!empty_vault_index(fd, "index.dat"));
    assert(!empty_vault_index(fd, "/not-index.dat"));
    assert(!empty_vault_index(fd, "/index.dat.bak"));
    assert(empty_vault_index(fd, "/index.dat") && empty_vault_index(fd, path));
    assert(lseek(fd, 0, SEEK_CUR) == 0);
    assert(!close(fd));
}

static void structured_import(const char *database_path) {
    assert(!storage_init_structured(database_path));
    assert(!storage_database());
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s-structured", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    assert(storage_init_structured(path));
    structured_headers(database_path);
    n = snprintf(path, sizeof(path), "%s-header-rewrite", database_path);
    assert(n > 0 && n < (int)sizeof(path));
    int fd = storage_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    reject_header_update(fd);
    assert(!storage_close(fd));
    char saved[8];
    assert(storage_probe(path, saved, sizeof(saved)) && !memcmp(saved, "RTBOARD5", 8));
    puts("PASS: repeated board header sync and rejected update on reopen");
    verify_pending_rows(database_path);
    verify_event_batch(database_path);
    verify_group_batch(database_path);
    verify_mail_batch(database_path);
    puts("PASS: mixed group masks, mail formats and attachment rollback");
    reject_event_batch(database_path);
    puts("PASS: last event insertion rejected, earlier rows rolled back and retried");
    puts("PASS: multi-block event flush, rollback and retry");
    reject_snapshot_target(database_path);
    replace_structured_stream(database_path);
    puts("PASS: structured replacement rollback and retry");
    const char *slash = strrchr(database_path, '/');
    assert(slash);
    n = snprintf(path, sizeof(path), "%.*s/index.dat", (int)(slash - database_path), database_path);
    assert(n > 0 && n < (int)sizeof(path));
    empty_index_headers(path);
    puts("PASS: vault import requires exact index path, empty header and unchanged cursor");
    int index_fd = open(path, O_WRONLY | O_TRUNC, 0);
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

/* Leave the database open for the stream checks only after ownership can
 * be acquired again following the failed initialization. */
static void retry_directory_sync(const char *database_path) {
    fail_directory_sync = 1;
    assert(!storage_init(database_path));
    assert(storage_database() == NULL);
    fail_directory_sync = 0;
    assert(storage_init(database_path));
    assert(storage_database() != NULL);
}

static void verify_body_reads(const char *path) {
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
}

int main(int argc, char **argv) {
    assert(argc == 2);
    cached_block_queries();
    stream_names();
    stream_boundaries();
    puts("PASS: empty, single-block and multi-block stream boundaries");
    puts("PASS: stream name limits and wide ID lookup");
    retry_directory_sync(argv[1]);
    char path[PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s-body", argv[1]);
    assert(written > 0 && written < (int)sizeof(path));
    verify_body_reads(path);
    written = snprintf(path, sizeof(path), "%s-blocks", argv[1]);
    assert(written > 0 && written < (int)sizeof(path));
    verify_block_rollback(path);
    written = snprintf(path, sizeof(path), "%s-sync", argv[1]);
    assert(written > 0 && written < (int)sizeof(path));
    verify_sync_rollback(path);
    written = snprintf(path, sizeof(path), "%s-import", argv[1]);
    assert(written > 0 && written < (int)sizeof(path));
    import_and_replace(path);
    storage_shutdown();
    assert(storage_database() == NULL);
    structured_import(argv[1]);
    return 0;
}
