/* Schema 2: authoritative domain rows. Encoded record headers retain ancillary
 * event attributes; title/body/identity/credentials live only in named columns.
 * This adapter keeps the established validators and offline compaction format. */
#include "record_bytes.h"
#include "board_frame.h"
#include "event_frame.h"
#include "mail_record.h"
#include "member_frame.h"
#include "vault_frame.h"
#define ROW_MAX (262144 + 256)
static int structured_requested;
static int storage_version;

/* Indices are persistent record_streams.kind values. Keep the header and the
 * SQL table together so a new event cannot shift just one of the mappings. */
static const struct {
    char magic[9];
    const char *table;
} record_kinds[] = {
    [0] = {"", ""},
    [1] = {"RTBOARD5", "article_records"},
    [2] = {"LNMAIL01", "mail_records"},
    [3] = {"RTMEMB01", "member_records"},
    [4] = {"LNPROF01", "profile_events"},
    [5] = {"LNBACC01", "board_access_events"},
    [6] = {"LNDOWN01", "download_events"},
    [7] = {"LNUSER01", "userlog_events"},
    [8] = {"LNCHAT01", "chat_events"},
    [9] = {"LNACTV01", "activity_events"},
    [10] = {"LNBDP001", "board_policy_events"},
    [11] = {"LNCAT001", "catalog_events"},
    [12] = {"LNSIG001", "sigop_events"},
    [13] = {"LNBMOV01", "board_move_events"},
    [14] = {"LNULOCK1", "userlog_lock_events"},
    [15] = {"RTMOD001", "moderation_events"},
    [16] = {"RTEXTRA1", "content_events"},
    [17] = {VAULT_INDEX_MAGIC, "vault_records"},
};

/* Schema 4 changed attachments without introducing a new stream kind. */
static int last_record_kind(int version) {
    if (version >= 5) {
        return 17;
    }
    return version >= 3 ? 16 : 3;
}

/* Both board formats use one table. Preserve the original header on disk. */
static int stream_kind(const unsigned char magic[8], int version) {
    if (!memcmp(magic, "RTBOARD4", 8)) {
        return 1;
    }
    const int last = last_record_kind(version);
    for (int kind = 1; kind <= last; kind++) {
        if (!memcmp(magic, record_kinds[kind].magic, 8)) {
            return kind;
        }
    }
    return 0;
}

/* The stored size includes the trailing four-byte checksum. */
static uint32_t event_sum(const unsigned char *r, size_t n) {
    return record_fnv1a(r, n - 4);
}

/* Parameter 1 is always the full stream ID. The caller owns the statement
 * slot and uses it for a single query until its stream or batch closes. */
static sqlite3_stmt *stream_statement(const Store *s, sqlite3_stmt **slot, const char *query) {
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
    /* A failed step can retain the caller's SQLITE_STATIC buffers. */
    int reset = sqlite3_reset(q);
    int cleared = sqlite3_clear_bindings(q);
    return reset == SQLITE_OK && cleared == SQLITE_OK;
}

/* Release bindings even when a later parameter or the write itself fails.
 * The caller owns the transaction and decides whether to roll it back. */
static int finish_stream_write(sqlite3_stmt *q, int bound) {
    int done = bound && sqlite3_step(q) == SQLITE_DONE;
    return reset_stream_statement(q) && done;
}

static sqlite3_stmt *prepare_record_stream(const Store *s, const char *query) {
    sqlite3_stmt *q = NULL;
    return stream_statement(s, &q, query);
}

/* Reset retains the stream ID. Always replace the exact or upper-bound
 * offset before stepping, also on the first use of a new reader. */
static int bind_record_offset(sqlite3_stmt *q, sqlite3_int64 at) {
    return q && sqlite3_bind_int64(q, 2, at) == SQLITE_OK;
}

/* Callers check each field's journal limit and retain its buffer until bindings are cleared.
 * Even empty fields use a non-NULL pointer and an explicit byte count. */
static int bind_record_text(sqlite3_stmt *q, int column, const unsigned char *text, size_t bytes) {
    return sqlite3_bind_text(q, column, (const char *)text, (int)bytes, SQLITE_STATIC) == SQLITE_OK;
}

/* A reader and a writer have independent statements, even during
 * verification of a row just inserted by the writer. */
typedef struct {
    const struct NormalSpec *layout;
    sqlite3_stmt *attributes;
    sqlite3_stmt *children;
} RecordRelations;

static void close_record_relations(RecordRelations *relations) {
    sqlite3_finalize(relations->children);
    sqlite3_finalize(relations->attributes);
}

/* A stream has one child list type. Bind a fresh parent offset even for
 * empty lists. Child IDs and ordinal numbers are integers, never borrowed. */
static sqlite3_stmt *record_children_at(Store *s, RecordRelations *relations, sqlite3_int64 offset,
                                        const char *query) {
    if (!relations->children) {
        relations->children = prepare_record_stream(s, query);
    }
    return bind_record_offset(relations->children, offset) ? relations->children : NULL;
}

/* One reader belongs to one block read or flush. A child query must
 * not reset the parent while decoded text still borrows its SQLite buffers. */
typedef struct {
    Store *store;
    sqlite3_stmt *parent;
    RecordRelations relations;
} RecordReader;

static void close_record_reader(RecordReader *reader) {
    close_record_relations(&reader->relations);
    sqlite3_finalize(reader->parent);
}

/* One flush has a single stream, table and parent layout. The store and
 * input rows are borrowed. Finalize before releasing the scratch row,
 * including when a partial bind or insert aborts the transaction. */
typedef struct {
    Store *store;
    sqlite3_stmt *parent;
    RecordRelations relations;
    Store check;
    RecordReader verifier;
} RecordWriter;

static void close_record_writer(RecordWriter *writer) {
    close_record_reader(&writer->verifier);
    free(writer->check.row_cache);
    close_record_relations(&writer->relations);
    sqlite3_finalize(writer->parent);
}

/** Bind both keys for this row. Only the first row builds the INSERT.
 * The caller must finish the write before changing any borrowed buffers.
 */
static sqlite3_stmt *begin_record_insert(RecordWriter *writer, sqlite3_int64 offset,
                                         const char *values) {
    Store *s = writer->store;
    char query[160] = "";
    if (!writer->parent) {
        int n = snprintf(query, sizeof(query), "INSERT INTO %s VALUES(%s)",
                         record_kinds[s->kind].table, values);
        if (n <= 0 || (size_t)n >= sizeof(query)) {
            return NULL;
        }
    }
    sqlite3_stmt *q = stream_statement(s, &writer->parent, query);
    return bind_record_offset(q, offset) ? q : NULL;
}

/* Attributes can live on the caller's stack. Even if clearing bindings
 * fails, no statement may borrow them when the caller returns. */
static int finish_record_insert(RecordWriter *writer, int bound) {
    if (!finish_stream_write(writer->parent, bound)) {
        sqlite3_finalize(writer->parent);
        writer->parent = NULL;
        return 0;
    }
    return 1;
}

/* Reset retains the stream ID and current parent offset. Each child
 * must bind all remaining columns before stepping. */
static int insert_record_child(sqlite3_stmt *q) {
    return sqlite3_step(q) == SQLITE_DONE && sqlite3_reset(q) == SQLITE_OK;
}

#include "storage_normalized.inc"
static int verify_inserted_record(RecordWriter *writer, sqlite3_int64 offset,
                                  const unsigned char *r, size_t n);
#include "storage_vault.inc"

/* Only fixed identifiers and column definitions enter this SQL. Event and
 * domain tables share their key, foreign key and actor index. */
static int create_record_table(sqlite3 *db, int kind) {
    static const char event_columns[] =
        "event_type INTEGER NOT NULL,sequence INTEGER NOT NULL,actor_id INTEGER NOT NULL,"
        "target_id INTEGER NOT NULL,created_at INTEGER NOT NULL,text TEXT NOT NULL,"
        "checksum INTEGER NOT NULL,flags INTEGER NOT NULL,context_id INTEGER NOT NULL";
    static const char domain_columns[] =
        "length INTEGER NOT NULL CHECK(length BETWEEN 128 AND 262400),record_id INTEGER NOT NULL,"
        "parent_id INTEGER NOT NULL,actor_id INTEGER NOT NULL,recipient_id INTEGER NOT NULL,"
        "created_at INTEGER NOT NULL,title TEXT NOT NULL,body TEXT NOT NULL,login TEXT NOT NULL,"
        "salt BLOB NOT NULL,password_hash BLOB NOT NULL,attributes BLOB NOT NULL,"
        "event_type INTEGER NOT NULL,sender_id INTEGER NOT NULL";
    const char *table = record_kinds[kind].table;
    const int event = kind >= 4;
    char query[4096];
    int bytes = snprintf(
        query, sizeof(query),
        "CREATE TABLE IF NOT EXISTS %s(stream INTEGER NOT NULL REFERENCES streams(id) "
        "ON DELETE CASCADE,offset INTEGER NOT NULL,%s,PRIMARY KEY(stream,offset)) WITHOUT ROWID;"
        "CREATE INDEX IF NOT EXISTS %s_%s ON %s(stream,%s);"
        "CREATE INDEX IF NOT EXISTS %s_actor ON %s(stream,actor_id,created_at);",
        table, event ? event_columns : domain_columns, table, event ? "target" : "identity", table,
        event ? "target_id,created_at" : "record_id", table, table);
    return bytes > 0 && (size_t)bytes < sizeof(query) && sql(db, query);
}

static int row_schema(sqlite3 *db) {
    const int last = last_record_kind(storage_version);
    char schema[512];
    int bytes =
        snprintf(schema, sizeof(schema),
                 "CREATE TABLE IF NOT EXISTS record_streams(stream INTEGER PRIMARY KEY "
                 "REFERENCES streams(id) ON DELETE CASCADE,kind INTEGER NOT NULL "
                 "CHECK(kind BETWEEN 1 AND %d),magic BLOB NOT NULL CHECK(length(magic)=8));",
                 last);
    if (bytes <= 0 || (size_t)bytes >= sizeof(schema) || !sql(db, schema)) {
        return 0;
    }
    /* Preserve the original creation order, including SQLite root page assignments. */
    for (int kind = 4; kind <= 16 && kind <= last; kind++) {
        if (!create_record_table(db, kind)) {
            return 0;
        }
    }
    for (int kind = 1; kind <= 3; kind++) {
        if (!create_record_table(db, kind)) {
            return 0;
        }
    }
    if (storage_version >= 4 &&
        !sql(
            db,
            "CREATE TABLE IF NOT EXISTS mail_attachments("
            "stream INTEGER NOT NULL,offset INTEGER NOT NULL,"
            "ordinal INTEGER NOT NULL CHECK(typeof(ordinal)='integer' AND ordinal BETWEEN 0 AND 15),"
            "file_id INTEGER NOT NULL CHECK(typeof(file_id)='integer' AND file_id BETWEEN 1 "
            "AND 2147483647),PRIMARY KEY(stream,offset,ordinal),UNIQUE(stream,offset,file_id),"
            "FOREIGN KEY(stream,offset) REFERENCES mail_records(stream,offset) ON DELETE CASCADE) "
            "WITHOUT ROWID;CREATE INDEX IF NOT EXISTS mail_attachments_file ON "
            "mail_attachments(file_id,stream,offset);")) {
        return 0;
    }
    if (storage_version >= 5 && (!normal_schema(db) || !vault_row_schema(db))) {
        return 0;
    }
    return 1;
}

/* Zero means an unstructured stream. Do not use that fallback for SQL errors. */
static int row_kind(const Store *s) {
    if (storage_version < 2) {
        return 0;
    }
    sqlite3_stmt *q = prepare_record_stream(s, "SELECT kind FROM record_streams WHERE stream=?");
    if (!q) {
        return -1;
    }
    int kind = 0;
    int rc = sqlite3_step(q);
    if (rc == SQLITE_ROW) {
        kind = sqlite3_column_int(q, 0);
    } else if (rc != SQLITE_DONE) {
        kind = -1;
    }
    sqlite3_finalize(q);
    return kind < 0 || kind > last_record_kind(storage_version) ? -1 : kind;
}

/* Only the fixed-size event streams (kinds 4..16) share these journal fields.
 * An offset of zero denotes an absent context or text field. */
typedef struct {
    size_t bytes;
    unsigned actor;
    unsigned target;
    unsigned context;
    unsigned stamp;
    unsigned text;
    unsigned limit;
} EventRowLayout;

static EventRowLayout event_row_layout(unsigned kind) {
    if (kind == 15) {
        return (EventRowLayout){
            .bytes = ACTION_BYTES,
            .actor = ACTION_ACTOR_OFFSET,
            .target = ACTION_TARGET_OFFSET,
            .context = ACTION_BOARD_OFFSET,
            .stamp = ACTION_TIME_OFFSET,
        };
    }
    if (kind == 16) {
        return (EventRowLayout){
            .bytes = EXTRA_ROW_BYTES,
            .actor = EXTRA_ACTOR_OFFSET,
            .target = EXTRA_TARGET_OFFSET,
            .context = EXTRA_ANCHOR_OFFSET,
            .stamp = EXTRA_TIME_OFFSET,
            .text = EXTRA_TEXT_OFFSET,
            .limit = EXTRA_TEXT_MAX,
        };
    }
    return (EventRowLayout){
        .bytes = DJ_ROW,
        .actor = DJ_ACTOR_OFFSET,
        .target = DJ_TARGET_OFFSET,
        .stamp = DJ_TIME_OFFSET,
        .text = DJ_TEXT_OFFSET,
        .limit = DJ_TEXT,
    };
}

static size_t row_size(unsigned kind, const unsigned char *r) {
    if (kind == 17) {
        return VAULT_RECORD_BYTES;
    }
    if (kind >= 4) {
        return event_row_layout(kind).bytes;
    }
    if (kind == 1) {
        return board_frame_measure(4, r);
    }
    if (kind == 2) {
        if (mail_record_compact(r[0])) {
            return mail_record_compact_size(r);
        }
        /* Reject an oversized legacy body before projecting it into columns. */
        return record_get32(r + MAIL_BODY_LENGTH_OFFSET) <= MAIL_LEGACY_BODY ? MAIL_LEGACY_ROW : 0;
    }
    if (member_frame_is_draft(r[0])) {
        return member_frame_measure_draft(r);
    }
    return MEMBER_ROW_BYTES;
}

static int decode_event_row(Store *s, sqlite3_int64 at, sqlite3_stmt *q) {
    const EventRowLayout layout = event_row_layout(s->kind);
    const size_t bytes = layout.bytes;
    const sqlite3_int64 offset = sqlite3_column_int64(q, 0);
    const int n = sqlite3_column_bytes(q, 6);
    const int event = sqlite3_column_int(q, 1);
    const int flags = sqlite3_column_int(q, 8);
    if (offset < 8 || (offset - 8) % (sqlite3_int64)bytes != 0 || at < offset ||
        at - offset >= (sqlite3_int64)bytes || n < 0 || (unsigned)n > layout.limit || event < 1 ||
        event > 255 || flags < 0 || flags > (layout.context ? 1 : 0)) {
        return 0;
    }
    unsigned char *r = s->row_cache;
    memset(r, 0, bytes);
    r[0] = (unsigned char)event;
    r[1] = (unsigned char)flags;
    record_put32(r + 4, (uint32_t)sqlite3_column_int64(q, 2));
    record_put32(r + layout.target, (uint32_t)sqlite3_column_int64(q, 4));
    record_put32(r + layout.actor, (uint32_t)sqlite3_column_int64(q, 3));
    const uint64_t stamp = (uint64_t)sqlite3_column_int64(q, 5);
    record_put64(r + layout.stamp, stamp);
    if (layout.context) {
        record_put32(r + layout.context, (uint32_t)sqlite3_column_int64(q, 9));
    }
    if (layout.text) {
        record_put32(r + layout.text - 4, (uint32_t)n);
        if (n) {
            const void *text = sqlite3_column_blob(q, 6);
            if (!text) {
                return 0;
            }
            memcpy(r + layout.text, text, (size_t)n);
        }
    }
    record_put32(r + bytes - 4, (uint32_t)sqlite3_column_int64(q, 7));
    if (event_sum(r, bytes) != record_get32(r + bytes - 4) ||
        (layout.text && memchr(r + layout.text, 0, (size_t)n))) {
        return 0;
    }
    s->row_at = offset;
    s->row_bytes = bytes;
    return 1;
}

/* SQLite preserves the timestamp and context of content records independently
 * of the flag. The RTEXTRA1 journal checks whether this event can use them. */
static int event_padding_valid(const unsigned char *r, EventRowLayout layout, unsigned text_size) {
    if (!layout.text) {
        return 1;
    }
    if (layout.context) {
        return extra_frame_padding(r, text_size);
    }
    return record_zero_range(r, layout.text + text_size, layout.bytes - 4);
}

static int insert_event_row(RecordWriter *writer, sqlite3_int64 offset, const unsigned char *r,
                            size_t n) {
    Store *s = writer->store;
    const EventRowLayout layout = event_row_layout(s->kind);
    const unsigned text_size = layout.text ? record_get32(r + layout.text - 4) : 0;
    if (n != layout.bytes || !r[0] || r[1] > (layout.context ? 1 : 0) || r[2] || r[3] ||
        text_size > layout.limit || memchr(r + layout.text, 0, text_size) ||
        event_sum(r, n) != record_get32(r + n - 4) || !event_padding_valid(r, layout, text_size)) {
        return 0;
    }
    sqlite3_stmt *q = begin_record_insert(writer, offset, "?,?,?,?,?,?,?,?,?,?,?");
    if (!q) {
        return 0;
    }
    const uint64_t stamp = record_get64(r + layout.stamp);
    const uint32_t context = layout.context ? record_get32(r + layout.context) : 0;
    int ok = sqlite3_bind_int(q, 3, r[0]) == SQLITE_OK &&
             sqlite3_bind_int64(q, 4, record_get32(r + 4)) == SQLITE_OK &&
             sqlite3_bind_int64(q, 5, record_get32(r + layout.actor)) == SQLITE_OK &&
             sqlite3_bind_int64(q, 6, record_get32(r + layout.target)) == SQLITE_OK &&
             sqlite3_bind_int64(q, 7, (sqlite3_int64)stamp) == SQLITE_OK &&
             bind_record_text(q, 8, r + layout.text, text_size) &&
             sqlite3_bind_int64(q, 9, record_get32(r + n - 4)) == SQLITE_OK &&
             sqlite3_bind_int(q, 10, r[1]) == SQLITE_OK &&
             sqlite3_bind_int64(q, 11, context) == SQLITE_OK;
    return finish_record_insert(writer, ok);
}

/* Text is borrowed from the current SQLite row or the caller's journal buffer.
 * The attributes buffer holds the inline representation, including the checksum.
 * Neither the pointers nor the scratch space survive the current load or insert. */
typedef struct {
    uint32_t id;
    uint32_t parent;
    uint32_t actor;
    uint32_t recipient;
    uint32_t sender;
    uint64_t created;
    const unsigned char *title;
    const unsigned char *body;
    const unsigned char *login;
    size_t title_bytes;
    size_t body_bytes;
    size_t login_bytes;
    unsigned char attributes[256];
    size_t attribute_bytes;
} RecordColumns;

static int member_row_has_credentials(const unsigned char *r) {
    return strchr("AJPQ", r[0]) != NULL;
}

static int record_text_fits(const RecordColumns *fields) {
    return fields->title_bytes <= 80 && fields->body_bytes <= 262144 && fields->login_bytes <= 32;
}

static int valid_record_numbers(sqlite3_stmt *q, int kind) {
    const int columns[] = {2, 3, 4, 5, 14};
    for (unsigned i = 0; i < sizeof(columns) / sizeof(*columns); i++) {
        sqlite3_int64 value = sqlite3_column_int64(q, columns[i]);
        if (sqlite3_column_type(q, columns[i]) != SQLITE_INTEGER || value < 0 ||
            value > UINT32_MAX) {
            return 0;
        }
    }
    sqlite3_int64 event = sqlite3_column_int64(q, 13);
    return sqlite3_column_type(q, 6) == SQLITE_INTEGER && sqlite3_column_int64(q, 6) >= 0 &&
           sqlite3_column_type(q, 13) == SQLITE_INTEGER && event >= 0 && event <= 255 &&
           (kind != 1 || !event);
}

/* Schema 4 moved attachment ids out of the mail header. Check the complete
 * sequence even when the header declares zero attachments. */
static int read_mail_attachments(RecordReader *reader, sqlite3_int64 offset, unsigned char *ids,
                                 unsigned count) {
    const char *query = "SELECT ordinal,file_id FROM mail_attachments "
                        "WHERE stream=? AND offset=? ORDER BY ordinal";
    sqlite3_stmt *q = record_children_at(reader->store, &reader->relations, offset, query);
    if (!q) {
        return 0;
    }
    unsigned seen = 0;
    int rc;
    while ((rc = sqlite3_step(q)) == SQLITE_ROW) {
        sqlite3_int64 file = sqlite3_column_int64(q, 1);
        if (seen >= count || sqlite3_column_int(q, 0) != (int)seen || file < 1 ||
            file > 2147483647) {
            break;
        }
        record_put32(ids + MAIL_FILE_ID_BYTES * seen, (uint32_t)file);
        seen++;
    }
    return sqlite3_reset(q) == SQLITE_OK && rc == SQLITE_DONE && seen == count;
}

static int read_record_attributes(RecordReader *reader, sqlite3_int64 offset,
                                  RecordColumns *fields) {
    sqlite3_stmt *q = reader->parent;
    const unsigned char *a = sqlite3_column_blob(q, 12);
    if (storage_version >= 5) {
        if (fields->attribute_bytes || sqlite3_column_type(q, 12) != SQLITE_BLOB) {
            return 0;
        }
        return read_normal_fields(reader, offset, sqlite3_column_int(q, 13), fields->attributes,
                                  &fields->attribute_bytes);
    }
    if (!a || !fields->attribute_bytes) {
        return 0;
    }
    memcpy(fields->attributes, a, fields->attribute_bytes);
    return 1;
}

static void restore_text(unsigned char *sizes, unsigned char *title, const RecordColumns *fields) {
    record_put32(sizes, (uint32_t)fields->title_bytes);
    record_put32(sizes + 4, (uint32_t)fields->body_bytes);
    if (fields->title_bytes) {
        memcpy(title, fields->title, fields->title_bytes);
    }
    if (fields->body_bytes) {
        memcpy(title + 80, fields->body, fields->body_bytes);
    }
}

static int restore_article(unsigned char *r, size_t n, const RecordColumns *fields) {
    if (fields->attribute_bytes != BOARD_RECORD_PREFIX + BOARD_V4_TRAILER ||
        n < BOARD_V4_BASE + fields->body_bytes) {
        return 0;
    }
    unsigned char *trailer = r + n - BOARD_V4_TRAILER;
    memcpy(r, fields->attributes, BOARD_RECORD_PREFIX);
    memcpy(trailer, fields->attributes + BOARD_RECORD_PREFIX, BOARD_V4_TRAILER);
    record_put32(r, fields->id | (record_get32(r) & BOARD_COMPACT_FLAG));
    record_put32(r + 4, fields->parent);
    restore_text(r + 8, r + BOARD_RECORD_PREFIX, fields);
    record_put64(trailer, fields->created);
    if (fields->login_bytes) {
        memcpy(trailer + BOARD_AUTHOR_OFFSET, fields->login, fields->login_bytes);
    }
    record_put32(trailer + BOARD_NUMBER_OFFSET, fields->recipient);
    return 1;
}

/* Through schema 3 the inline attributes end in IDs plus checksum.
 * Schema 4 and newer store the IDs separately, including for draft mail. */
static size_t mail_inline_tail_bytes(unsigned count) {
    return mail_record_tail_bytes(storage_version >= 4 ? 0 : count);
}

static int restore_mail(RecordReader *reader, sqlite3_int64 offset, size_t n,
                        const RecordColumns *fields) {
    if (fields->attribute_bytes < MAIL_TITLE_OFFSET + MAIL_CHECKSUM_BYTES) {
        return 0;
    }
    unsigned count = mail_record_attachment_count(fields->attributes);
    if (count > MAIL_RECORD_FILES_MAX) {
        return 0;
    }
    size_t tail = mail_record_tail_bytes(count);
    size_t inline_tail = mail_inline_tail_bytes(count);
    if (fields->attribute_bytes != MAIL_TITLE_OFFSET + inline_tail ||
        n < MAIL_BODY_OFFSET + fields->body_bytes + tail) {
        return 0;
    }
    unsigned char *r = reader->store->row_cache;
    if (storage_version >= 4 && !read_mail_attachments(reader, offset, r + n - tail, count)) {
        return 0;
    }
    memcpy(r + n - inline_tail, fields->attributes + MAIL_TITLE_OFFSET, inline_tail);
    memcpy(r, fields->attributes, MAIL_TITLE_OFFSET);
    record_put32(r + MAIL_ID_OFFSET, fields->id);
    record_put32(r + MAIL_ACTOR_OFFSET, fields->actor);
    record_put32(r + MAIL_SENDER_OFFSET, fields->sender);
    record_put32(r + MAIL_RECIPIENT_OFFSET, fields->recipient);
    record_put32(r + MAIL_PARENT_OFFSET, fields->parent);
    record_put64(r + MAIL_TIME_OFFSET, fields->created);
    restore_text(r + MAIL_TITLE_LENGTH_OFFSET, r + MAIL_TITLE_OFFSET, fields);
    return 1;
}

static int restore_member(unsigned char *r, size_t n, sqlite3_stmt *q,
                          const RecordColumns *fields) {
    const int event = sqlite3_column_int(q, 13);
    if (member_frame_is_draft(event)) {
        if (fields->attribute_bytes != MEMBER_DRAFT_TITLE_OFFSET + MEMBER_CHECKSUM_BYTES ||
            n < MEMBER_DRAFT_BASE + fields->body_bytes) {
            return 0;
        }
        memcpy(r, fields->attributes, MEMBER_DRAFT_TITLE_OFFSET);
        memcpy(r + n - MEMBER_CHECKSUM_BYTES, fields->attributes + MEMBER_DRAFT_TITLE_OFFSET,
               MEMBER_CHECKSUM_BYTES);
        restore_text(r + 20, r + MEMBER_DRAFT_TITLE_OFFSET, fields);
    } else {
        if (fields->attribute_bytes != MEMBER_ROW_BYTES) {
            return 0;
        }
        memcpy(r, fields->attributes, MEMBER_ROW_BYTES);
    }
    record_put32(r + 4, fields->id);
    if ((r[0] == 'A' || r[0] == 'J') && fields->login_bytes) {
        memcpy(r + 8, fields->login, fields->login_bytes);
    }
    if (member_row_has_credentials(r)) {
        if (sqlite3_column_bytes(q, 10) != 16 || sqlite3_column_bytes(q, 11) != 32) {
            return 0;
        }
        const void *salt = sqlite3_column_blob(q, 10);
        const void *hash = sqlite3_column_blob(q, 11);
        if (!salt || !hash) {
            return 0;
        }
        memcpy(r + 40, salt, 16);
        memcpy(r + 56, hash, 32);
    }
    return 1;
}

static int decode_record_row(RecordReader *reader, sqlite3_int64 at) {
    Store *s = reader->store;
    sqlite3_stmt *q = reader->parent;
    const sqlite3_int64 offset = sqlite3_column_int64(q, 0);
    const int length = sqlite3_column_int(q, 1);
    RecordColumns fields = {
        .attribute_bytes = (size_t)sqlite3_column_bytes(q, 12),
        .title_bytes = (size_t)sqlite3_column_bytes(q, 7),
        .body_bytes = (size_t)sqlite3_column_bytes(q, 8),
        .login_bytes = (size_t)sqlite3_column_bytes(q, 9),
    };
    if (length < 128 || length > ROW_MAX || offset < 8 || offset > at || at - offset >= length ||
        !record_text_fits(&fields) || fields.attribute_bytes > sizeof(fields.attributes)) {
        return 0;
    }
    if (storage_version >= 5 && !valid_record_numbers(q, s->kind)) {
        return 0;
    }
    unsigned char *r = s->row_cache;
    const size_t n = (size_t)length;
    memset(r, 0, n);
    if (!read_record_attributes(reader, offset, &fields)) {
        return 0;
    }
    fields.id = (uint32_t)sqlite3_column_int64(q, 2);
    fields.parent = (uint32_t)sqlite3_column_int64(q, 3);
    fields.actor = (uint32_t)sqlite3_column_int64(q, 4);
    fields.recipient = (uint32_t)sqlite3_column_int64(q, 5);
    fields.created = (uint64_t)sqlite3_column_int64(q, 6);
    fields.sender = (uint32_t)sqlite3_column_int64(q, 14);
    fields.title = sqlite3_column_blob(q, 7);
    fields.body = sqlite3_column_blob(q, 8);
    fields.login = sqlite3_column_blob(q, 9);
    if ((!fields.title && fields.title_bytes) || (!fields.body && fields.body_bytes) ||
        (!fields.login && fields.login_bytes)) {
        return 0;
    }
    int ok;
    if (s->kind == 1) {
        ok = restore_article(r, n, &fields);
    } else if (s->kind == 2) {
        ok = restore_mail(reader, offset, n, &fields);
    } else {
        ok = restore_member(r, n, q, &fields);
    }
    if (!ok || row_size((unsigned)s->kind, r) != n ||
        (storage_version >= 5 && event_sum(r, n) != record_get32(r + n - 4))) {
        return 0;
    }
    s->row_at = offset;
    s->row_bytes = n;
    return 1;
}

/** All three record layouts locate the last row starting at or before at.
 * The decoder must still check that the row covers the requested byte. */
static sqlite3_stmt *prepare_row_reader(const Store *s) {
    const char *columns;
    if (s->kind == 17) {
        columns = "event_type,file_id,size,created_at,sha256,name,description,publisher,category,"
                  "actor,text,checksum,offset";
    } else if (s->kind >= 4) {
        columns = "offset,event_type,sequence,actor_id,target_id,created_at,text,checksum,flags,"
                  "context_id";
    } else {
        columns = "offset,length,record_id,parent_id,actor_id,recipient_id,created_at,title,body,"
                  "login,salt,password_hash,attributes,event_type,sender_id";
    }
    char query[512];
    int n = snprintf(query, sizeof(query),
                     "SELECT %s FROM %s WHERE stream=? AND offset<=? ORDER BY offset DESC LIMIT 1",
                     columns, record_kinds[s->kind].table);
    if (n < 0 || (size_t)n >= sizeof(query)) {
        return NULL;
    }
    return prepare_record_stream(s, query);
}

/* Reset the parent only after all child rows have been read. */
static int read_row_at(RecordReader *reader, sqlite3_int64 at) {
    Store *s = reader->store;
    if (s->row_cache && at >= s->row_at && at - s->row_at < (sqlite3_int64)s->row_bytes) {
        return 1;
    }
    /* Rebuilding a different row overwrites the buffer before all checks finish. */
    s->row_bytes = 0;
    if (!s->row_cache) {
        s->row_cache = malloc(ROW_MAX);
        if (!s->row_cache) {
            return 0;
        }
    }
    if (!reader->parent) {
        reader->parent = prepare_row_reader(s);
    }
    sqlite3_stmt *q = reader->parent;
    if (!bind_record_offset(q, at)) {
        return 0;
    }
    int ok = 0;
    if (sqlite3_step(q) == SQLITE_ROW) {
        if (s->kind == 17) {
            ok = decode_vault_row(s, at, q);
        } else if (s->kind >= 4) {
            ok = decode_event_row(s, at, q);
        } else {
            ok = decode_record_row(reader, at);
        }
    }
    if (sqlite3_reset(q) != SQLITE_OK || !ok) {
        s->row_bytes = 0;
        return 0;
    }
    return 1;
}

static int read_record_magic(const Store *s, unsigned char *out) {
    sqlite3_stmt *q = prepare_record_stream(s, "SELECT magic FROM record_streams WHERE stream=?");
    if (!q) {
        return 0;
    }
    int ok = sqlite3_step(q) == SQLITE_ROW && sqlite3_column_bytes(q, 0) == 8;
    const void *magic = ok ? sqlite3_column_blob(q, 0) : NULL;
    if (!magic) {
        sqlite3_finalize(q);
        return 0;
    }
    memcpy(out, magic, 8);
    sqlite3_finalize(q);
    return 1;
}

static int row_block(Store *s, sqlite3_int64 number, unsigned char *out) {
    if (number < 0 || number > INT64_MAX / BLOCK) {
        return 0;
    }
    sqlite3_int64 begin = number * BLOCK;
    sqlite3_int64 end = s->length;
    if (end > begin && end - begin > BLOCK) {
        end = begin + BLOCK;
    }
    memset(out, 0, BLOCK);
    if (begin == 0 && end && !read_record_magic(s, out)) {
        return 0;
    }
    RecordReader reader = {.store = s};
    sqlite3_int64 at = begin < 8 ? 8 : begin;
    while (at < end) {
        if (!read_row_at(&reader, at)) {
            break;
        }
        size_t within = (size_t)(at - s->row_at);
        size_t available = s->row_bytes - within;
        size_t n = (size_t)(end - at);
        if (n > available) {
            n = available;
        }
        memcpy(out + (at - begin), s->row_cache + within, n);
        at += (sqlite3_int64)n;
    }
    close_record_reader(&reader);
    return at >= end;
}

static void collect_text(RecordColumns *fields, const unsigned char *sizes,
                         const unsigned char *title) {
    fields->title_bytes = record_get32(sizes);
    fields->body_bytes = record_get32(sizes + 4);
    fields->title = title;
    fields->body = title + 80;
}

static void collect_article(RecordColumns *fields, const unsigned char *r, size_t n) {
    const unsigned char *trailer = r + n - BOARD_V4_TRAILER;
    fields->id = record_get32(r) & ~BOARD_COMPACT_FLAG;
    fields->parent = record_get32(r + 4);
    collect_text(fields, r + 8, r + BOARD_RECORD_PREFIX);
    fields->login = trailer + BOARD_AUTHOR_OFFSET;
    fields->login_bytes = strnlen((const char *)fields->login, BOARD_RECORD_AUTHOR);
    fields->created = record_get64(trailer);
    fields->recipient = record_get32(trailer + BOARD_NUMBER_OFFSET);
    /* Only the variable-size marker and checksum remain in the zeroed attributes. */
    fields->attribute_bytes = BOARD_RECORD_PREFIX + BOARD_V4_TRAILER;
    record_put32(fields->attributes, record_get32(r) & BOARD_COMPACT_FLAG);
    memcpy(fields->attributes + fields->attribute_bytes - BOARD_CHECKSUM_BYTES,
           r + n - BOARD_CHECKSUM_BYTES, BOARD_CHECKSUM_BYTES);
}

static void collect_mail(RecordColumns *fields, const unsigned char *r, size_t n) {
    fields->id = record_get32(r + MAIL_ID_OFFSET);
    fields->parent = record_get32(r + MAIL_PARENT_OFFSET);
    fields->sender = record_get32(r + MAIL_SENDER_OFFSET);
    fields->actor = record_get32(r + MAIL_ACTOR_OFFSET);
    fields->recipient = record_get32(r + MAIL_RECIPIENT_OFFSET);
    collect_text(fields, r + MAIL_TITLE_LENGTH_OFFSET, r + MAIL_TITLE_OFFSET);
    fields->created = record_get64(r + MAIL_TIME_OFFSET);
    memcpy(fields->attributes, r, MAIL_ID_OFFSET);
    size_t inline_tail = mail_inline_tail_bytes(mail_record_attachment_count(r));
    fields->attribute_bytes = MAIL_TITLE_OFFSET + inline_tail;
    memcpy(fields->attributes + MAIL_TITLE_OFFSET, r + n - inline_tail, inline_tail);
}

static void collect_member(RecordColumns *fields, const unsigned char *r, size_t n) {
    fields->id = record_get32(r + 4);
    unsigned char *a = fields->attributes;
    if (member_frame_is_draft(r[0])) {
        collect_text(fields, r + 20, r + MEMBER_DRAFT_TITLE_OFFSET);
        memcpy(a, r, MEMBER_DRAFT_TITLE_OFFSET);
        memcpy(a + MEMBER_DRAFT_TITLE_OFFSET, r + n - MEMBER_CHECKSUM_BYTES, MEMBER_CHECKSUM_BYTES);
        fields->attribute_bytes = MEMBER_DRAFT_TITLE_OFFSET + MEMBER_CHECKSUM_BYTES;
        memset(a + 20, 0, 8);
    } else {
        memcpy(a, r, MEMBER_ROW_BYTES);
        fields->attribute_bytes = MEMBER_ROW_BYTES;
    }
    memset(a + 4, 0, 4);
    if (r[0] == 'A' || r[0] == 'J') {
        fields->login = r + 8;
        fields->login_bytes = strnlen((const char *)fields->login, 32);
        memset(a + 8, 0, 32);
    }
    if (member_row_has_credentials(r)) {
        memset(a + 40, 0, 48);
    }
}

/* Schema 5 stores attributes in child tables. Credentials are present only
 * for particular member events, never for article or mail records. */
static int bind_record_payload(sqlite3_stmt *q, const Store *s, const unsigned char *r,
                               const RecordColumns *fields) {
    const int auth = s->kind == 3 && member_row_has_credentials(r);
    const int inline_bytes = storage_version >= 5 ? 0 : (int)fields->attribute_bytes;
    return bind_record_text(q, 9, fields->title, fields->title_bytes) &&
           bind_record_text(q, 10, fields->body, fields->body_bytes) &&
           bind_record_text(q, 11, fields->login, fields->login_bytes) &&
           sqlite3_bind_blob(q, 12, r + 40, auth ? 16 : 0, SQLITE_STATIC) == SQLITE_OK &&
           sqlite3_bind_blob(q, 13, r + 56, auth ? 32 : 0, SQLITE_STATIC) == SQLITE_OK &&
           sqlite3_bind_blob(q, 14, fields->attributes, inline_bytes, SQLITE_STATIC) == SQLITE_OK;
}

/* An absent value is a non-NULL, zero-length field in the existing schema. */
static int insert_record_columns(RecordWriter *writer, sqlite3_int64 offset, const unsigned char *r,
                                 size_t n, const RecordColumns *fields) {
    Store *s = writer->store;
    sqlite3_stmt *q = begin_record_insert(writer, offset, "?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?");
    if (!q) {
        return 0;
    }
    int ok = sqlite3_bind_int64(q, 3, (sqlite3_int64)n) == SQLITE_OK &&
             sqlite3_bind_int64(q, 4, fields->id) == SQLITE_OK &&
             sqlite3_bind_int64(q, 5, fields->parent) == SQLITE_OK &&
             sqlite3_bind_int64(q, 6, fields->actor) == SQLITE_OK &&
             sqlite3_bind_int64(q, 7, fields->recipient) == SQLITE_OK &&
             sqlite3_bind_int64(q, 8, (sqlite3_int64)fields->created) == SQLITE_OK &&
             bind_record_payload(q, s, r, fields) &&
             sqlite3_bind_int(q, 15, s->kind == 1 ? 0 : r[0]) == SQLITE_OK &&
             sqlite3_bind_int64(q, 16, fields->sender) == SQLITE_OK;
    return finish_record_insert(writer, ok);
}

static int insert_mail_attachments(RecordWriter *writer, sqlite3_int64 offset,
                                   const unsigned char *r, size_t n) {
    const unsigned count = mail_record_attachment_count(r);
    if (count > MAIL_RECORD_FILES_MAX) {
        return 0;
    }
    const char *query = "INSERT INTO mail_attachments VALUES(?,?,?,?)";
    sqlite3_stmt *q = record_children_at(writer->store, &writer->relations, offset, query);
    if (!q) {
        return 0;
    }
    const unsigned char *ids = r + n - mail_record_tail_bytes(count);
    int ok = 1;
    for (unsigned i = 0; ok && i < count; i++) {
        ok = sqlite3_bind_int(q, 3, (int)i) == SQLITE_OK &&
             sqlite3_bind_int64(q, 4, record_get32(ids + MAIL_FILE_ID_BYTES * i)) == SQLITE_OK &&
             insert_record_child(q);
    }
    return ok;
}

/** Read the inserted row inside the writer's transaction. Reuse statements
 * and scratch space, never the decoded bytes or the caller's cache.
 * Only the connection and stream identity are borrowed from the open handle.
 */
static int verify_inserted_record(RecordWriter *writer, sqlite3_int64 offset,
                                  const unsigned char *r, size_t n) {
    Store *check = &writer->check;
    if (!writer->verifier.store) {
        check->db = writer->store->db;
        check->id = writer->store->id;
        check->kind = writer->store->kind;
        writer->verifier.store = check;
    }
    check->row_bytes = 0;
    return read_row_at(&writer->verifier, offset) && check->row_bytes == n &&
           !memcmp(check->row_cache, r, n);
}

static int write_record(RecordWriter *writer, sqlite3_int64 offset, const unsigned char *r,
                        size_t n) {
    Store *s = writer->store;
    if (s->kind == 17) {
        return vault_row_insert(writer, offset, r, n);
    }
    if (n < 32 || n > ROW_MAX ||
        (s->kind <= 3 && (n < 128 || row_size((unsigned)s->kind, r) != n))) {
        return 0;
    }
    if (s->kind >= 4) {
        return insert_event_row(writer, offset, r, n);
    }
    RecordColumns fields = {.title = r, .body = r, .login = r};
    if (s->kind == 1) {
        collect_article(&fields, r, n);
    } else if (s->kind == 2) {
        collect_mail(&fields, r, n);
    } else {
        collect_member(&fields, r, n);
    }
    if (!record_text_fits(&fields)) {
        return 0;
    }
    if (!insert_record_columns(writer, offset, r, n, &fields)) {
        return 0;
    }
    if (storage_version >= 5 && !write_normal_fields(writer, offset, s->kind == 1 ? 0 : r[0],
                                                     fields.attributes, fields.attribute_bytes)) {
        return 0;
    }
    if (storage_version >= 4 && s->kind == 2 && !insert_mail_attachments(writer, offset, r, n)) {
        return 0;
    }
    return storage_version < 5 || verify_inserted_record(writer, offset, r, n);
}
