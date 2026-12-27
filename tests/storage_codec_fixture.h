/* The codec tests use isolated rows without opening runtime descriptors. */
#ifndef STORAGE_CODEC_FIXTURE_H
#define STORAGE_CODEC_FIXTURE_H

typedef struct Store {
    sqlite3 *db;
    sqlite3_int64 id;
    sqlite3_int64 row_at;
    sqlite3_int64 length;
    int kind;
    size_t row_bytes;
    unsigned char *row_cache;
} Store;

static int sql(sqlite3 *db, const char *text) {
    return sqlite3_exec(db, text, NULL, NULL, NULL) == SQLITE_OK;
}

#define BLOCK 4096
#include "storage_records.inc"

static int row_load(Store *s, sqlite3_int64 at) {
    RecordReader reader = {.store = s};
    int ok = read_row_at(&reader, at);
    close_record_reader(&reader);
    return ok;
}

static int row_insert(Store *s, sqlite3_int64 offset, const unsigned char *row, size_t bytes) {
    RecordWriter writer = {.store = s};
    int ok = write_record(&writer, offset, row, bytes);
    close_record_writer(&writer);
    return ok;
}

#endif
