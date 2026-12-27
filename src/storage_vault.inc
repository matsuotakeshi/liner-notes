#include "vault_checksum.h"

/* The schema below persists this stride in a CHECK constraint. */
_Static_assert(VAULT_RECORD_BYTES == 640 && VAULT_HEADER_BYTES == 8, "vault SQL alignment");

/* Vault and mail-attachment vault share a format, but keep separate stream IDs. */
static int vault_row_schema(sqlite3 *db) {
    return sql(
        db,
        "CREATE TABLE IF NOT EXISTS vault_records("
        "stream INTEGER NOT NULL REFERENCES streams(id) ON DELETE CASCADE,offset INTEGER NOT NULL CHECK(offset>=8 AND (offset-8)%640=0),"
        "event_type INTEGER NOT NULL CHECK(event_type BETWEEN 1 AND 255),file_id INTEGER NOT NULL CHECK(file_id BETWEEN 0 AND 2147483647),"
        "size INTEGER NOT NULL CHECK(size BETWEEN 0 AND 4294967295),created_at INTEGER NOT NULL CHECK(created_at>=0),"
        "sha256 BLOB NOT NULL CHECK(length(sha256) IN (0,32)),name TEXT NOT NULL CHECK(length(CAST(name AS BLOB))<=100),"
        "description TEXT NOT NULL CHECK(length(CAST(description AS BLOB))<=240),publisher TEXT NOT NULL CHECK(length(CAST(publisher AS BLOB))<=79),"
        "category TEXT NOT NULL CHECK(length(CAST(category AS BLOB))<=48),actor TEXT NOT NULL CHECK(length(CAST(actor AS BLOB))<=79),"
        "text TEXT NOT NULL CHECK(length(CAST(text AS BLOB))<=240),checksum BLOB NOT NULL CHECK(length(checksum)=32),"
        "PRIMARY KEY(stream,offset)) WITHOUT ROWID;"
        "CREATE INDEX IF NOT EXISTS vault_record_file ON vault_records(stream,file_id,offset);"
        "CREATE INDEX IF NOT EXISTS vault_record_date ON vault_records(stream,created_at,offset);");
}

/* File entries and other events use overlapping parts of the same record.
 * Only lowercase entries carry a category. Keep the six fields in SQL order. */
typedef struct {
    unsigned length_at;
    unsigned text_at;
    unsigned limit;
    enum { VAULT_FILE_TEXT, VAULT_PATH_TEXT, VAULT_EVENT_TEXT } use;
} VaultTextField;

static const VaultTextField vault_text_fields[] = {
    {52, 60, 100, VAULT_FILE_TEXT},   /* name */
    {56, 188, 240, VAULT_FILE_TEXT},  /* description */
    {524, 444, 79, VAULT_FILE_TEXT},  /* publisher */
    {528, 532, 48, VAULT_PATH_TEXT},  /* category */
    {16, 24, 79, VAULT_EVENT_TEXT},   /* actor */
    {20, 104, 240, VAULT_EVENT_TEXT}, /* text */
};

static int vault_field_used(const VaultTextField *field, int entry, unsigned char tag) {
    if (field->use == VAULT_PATH_TEXT) {
        return vault_frame_has_category(tag);
    }
    return field->use == VAULT_FILE_TEXT ? entry : !entry;
}

/** Restore only represented fields. SQL text in unused columns is invalid,
 * even if the remaining bytes would pass the checksum. */
static int restore_vault_text(sqlite3_stmt *q, unsigned char *r, int entry) {
    for (size_t i = 0; i < sizeof(vault_text_fields) / sizeof(*vault_text_fields); i++) {
        const VaultTextField *field = &vault_text_fields[i];
        int column = (int)i + 5;
        if (sqlite3_column_type(q, column) != SQLITE_TEXT) {
            return 0;
        }
        int bytes = sqlite3_column_bytes(q, column);
        if (bytes < 0 || (unsigned)bytes > field->limit) {
            return 0;
        }
        if (!bytes) {
            continue;
        }
        const void *value = sqlite3_column_blob(q, column);
        if (!vault_field_used(field, entry, r[0]) || !value || memchr(value, 0, (size_t)bytes)) {
            return 0;
        }
        record_put32(r + field->length_at, (uint32_t)bytes);
        memcpy(r + field->text_at, value, (size_t)bytes);
    }
    return 1;
}

static int vault_row_encode(sqlite3_stmt *q, unsigned char r[VAULT_RECORD_BYTES]) {
    memset(r, 0, VAULT_RECORD_BYTES);
    for (int i = 0; i < 4; i++) {
        if (sqlite3_column_type(q, i) != SQLITE_INTEGER || sqlite3_column_int64(q, i) < 0) {
            return 0;
        }
    }
    sqlite3_int64 event = sqlite3_column_int64(q, 0);
    sqlite3_int64 id = sqlite3_column_int64(q, 1);
    sqlite3_int64 size = sqlite3_column_int64(q, 2);
    sqlite3_int64 stamp = sqlite3_column_int64(q, 3);
    if (event < 1 || event > 255 || id > 2147483647 || size > UINT32_MAX) {
        return 0;
    }
    r[0] = (unsigned char)event;
    record_put32(r + VAULT_ID_OFFSET, (uint32_t)id);
    int entry = vault_frame_is_entry(r[0]);
    if (!entry && !strchr("BnoijkpvCHPXESFOTNQ", (int)event)) {
        return 0;
    }
    unsigned at = entry ? VAULT_FILE_TIME_OFFSET : VAULT_EVENT_TIME_OFFSET;
    record_put64(r + at, stamp);
    if (sqlite3_column_type(q, 4) != SQLITE_BLOB ||
        sqlite3_column_bytes(q, 4) != (entry ? VAULT_FILE_HASH_BYTES : 0) ||
        sqlite3_column_type(q, 11) != SQLITE_BLOB || sqlite3_column_bytes(q, 11) != VAULT_CHECKSUM_BYTES) {
        return 0;
    }
    if (entry) {
        record_put32(r + VAULT_SIZE_OFFSET, (uint32_t)size);
        memcpy(r + VAULT_FILE_HASH_OFFSET, sqlite3_column_blob(q, 4), VAULT_FILE_HASH_BYTES);
    } else if (size) {
        return 0;
    }
    if (!restore_vault_text(q, r, entry)) {
        return 0;
    }
    memcpy(r + VAULT_PAYLOAD_BYTES, sqlite3_column_blob(q, 11), VAULT_CHECKSUM_BYTES);
    return vault_frame_checksum_valid(r);
}

static int decode_vault_row(Store *s, sqlite3_int64 at, sqlite3_stmt *q) {
    sqlite3_int64 offset = sqlite3_column_int64(q, 12);
    if (offset < VAULT_HEADER_BYTES || (offset - VAULT_HEADER_BYTES) % VAULT_RECORD_BYTES || at < offset || at - offset >= VAULT_RECORD_BYTES ||
        !vault_row_encode(q, s->row_cache)) {
        return 0;
    }
    s->row_at = offset;
    s->row_bytes = VAULT_RECORD_BYTES;
    return 1;
}

/** Bind unused columns as empty text without reading another layout's length.
 * The caller retains the record until the bindings are cleared. */
static int bind_vault_text(sqlite3_stmt *q, const unsigned char *r, int entry) {
    for (size_t i = 0; i < sizeof(vault_text_fields) / sizeof(*vault_text_fields); i++) {
        const VaultTextField *field = &vault_text_fields[i];
        unsigned n = vault_field_used(field, entry, r[0]) ? record_get32(r + field->length_at) : 0;
        if (n > field->limit || !bind_record_text(q, (int)i + 8, r + field->text_at, n)) {
            return 0;
        }
    }
    return 1;
}

static int vault_row_insert(RecordWriter *writer, sqlite3_int64 offset, const unsigned char *r,
                            size_t bytes) {
    if (bytes != VAULT_RECORD_BYTES) {
        return 0;
    }
    int entry = vault_frame_is_entry(r[0]);
    unsigned stamp_at = entry ? VAULT_FILE_TIME_OFFSET : VAULT_EVENT_TIME_OFFSET;
    uint64_t stamp = record_get64(r + stamp_at);
    if (stamp > INT64_MAX) {
        return 0;
    }
    sqlite3_stmt *q = begin_record_insert(writer, offset, "?,?,?,?,?,?,?,?,?,?,?,?,?,?");
    if (!q) {
        return 0;
    }
    int ok = sqlite3_bind_int(q, 3, r[0]) == SQLITE_OK &&
             sqlite3_bind_int64(q, 4, record_get32(r + VAULT_ID_OFFSET)) == SQLITE_OK &&
             sqlite3_bind_int64(q, 5, entry ? record_get32(r + VAULT_SIZE_OFFSET) : 0) == SQLITE_OK &&
             sqlite3_bind_int64(q, 6, (sqlite3_int64)stamp) == SQLITE_OK &&
             sqlite3_bind_blob(q, 7, r + VAULT_FILE_HASH_OFFSET, entry ? VAULT_FILE_HASH_BYTES : 0, SQLITE_STATIC) == SQLITE_OK &&
             bind_vault_text(q, r, entry) &&
             sqlite3_bind_blob(q, 14, r + VAULT_PAYLOAD_BYTES, VAULT_CHECKSUM_BYTES, SQLITE_STATIC) == SQLITE_OK;
    if (!finish_record_insert(writer, ok)) {
        return 0;
    }
    /* Reject unrepresented bytes, corrupt checksums and noncanonical layouts. */
    unsigned char canonical[VAULT_RECORD_BYTES];
    writer->check.row_cache = canonical;
    int verified = verify_inserted_record(writer, offset, r, sizeof(canonical));
    writer->check.row_cache = NULL;
    return verified;
}
