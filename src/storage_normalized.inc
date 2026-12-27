/* Schema 5 field relations. Parent and child inserts share storage_sync's
 * transaction. Bounds and exact reconstruction reject unsupported encodings. */
#include "group_bits.h"
#include <stdarg.h>
typedef struct {
    const char *name;
    unsigned at, width;
} NormalField;
typedef struct NormalSpec {
    const char *table, *parent, *events;
    unsigned bytes, count;
    const NormalField *fields;
} NormalSpec;
#include "storage_normalized_fields.inc"
static const NormalSpec *normal_spec(int kind, int event) {
    for (size_t i = 0; i < sizeof(normal_specs) / sizeof(*normal_specs); i++) {
        const NormalSpec *s = &normal_specs[i];
        if (!strcmp(s->parent, record_kinds[kind].table) &&
            (!*s->events || (event && strchr(s->events, event)))) {
            return s;
        }
    }
    return NULL;
}
/* Only generated identifiers and fixed SQL enter the statement text. Values
 * from journal records are always bound separately. */
static int normal_sql(char *query, size_t capacity, size_t *used, const char *format, ...) {
    if (*used >= capacity) {
        return 0;
    }
    size_t remaining = capacity - *used;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(query + *used, remaining, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= remaining) {
        return 0;
    }
    *used += (size_t)n;
    return 1;
}

static int normal_table(sqlite3 *db, const NormalSpec *spec) {
    char query[4096];
    size_t used = 0;
    if (!normal_sql(query, sizeof(query), &used,
                    "CREATE TABLE IF NOT EXISTS %s(stream INTEGER NOT NULL,offset INTEGER NOT NULL",
                    spec->table)) {
        return 0;
    }
    for (unsigned i = 0; i < spec->count; i++) {
        const NormalField *field = &spec->fields[i];
        const char *limit = field->width == 1   ? "255"
                            : field->width == 4 ? "4294967295"
                                                : "9223372036854775807";
        if (!normal_sql(query, sizeof(query), &used,
                        ",%s INTEGER NOT NULL CHECK(typeof(%s)='integer' AND %s BETWEEN 0 AND %s)",
                        field->name, field->name, field->name, limit)) {
            return 0;
        }
    }
    if (!normal_sql(
            query, sizeof(query), &used,
            ",PRIMARY KEY(stream,offset),FOREIGN KEY(stream,offset) REFERENCES %s(stream,offset) ON DELETE CASCADE) WITHOUT ROWID;",
            spec->parent) ||
        !sql(db, query)) {
        return 0;
    }
    if (!*spec->events) {
        return 1;
    }
    used = 0;
    return normal_sql(
               query, sizeof(query), &used,
               "CREATE TRIGGER IF NOT EXISTS %s_event BEFORE INSERT ON %s WHEN NOT EXISTS(SELECT 1 FROM %s WHERE stream=NEW.stream AND offset=NEW.offset AND instr('%s',char(event_type))>0) BEGIN SELECT RAISE(ABORT,'Wrong normalized event type');END;",
               spec->table, spec->table, spec->parent, spec->events) &&
           sql(db, query);
}

static int normal_schema(sqlite3 *db) {
    for (size_t i = 0; i < sizeof(normal_specs) / sizeof(*normal_specs); i++) {
        if (!normal_table(db, &normal_specs[i])) {
            return 0;
        }
    }
    return sql(
        db,
        "CREATE TABLE IF NOT EXISTS member_event_groups(stream INTEGER NOT NULL,offset INTEGER NOT NULL,group_id INTEGER NOT NULL CHECK(typeof(group_id)='integer' AND group_id BETWEEN 1 AND 100),PRIMARY KEY(stream,offset,group_id),FOREIGN KEY(stream,offset) REFERENCES member_records(stream,offset) ON DELETE CASCADE) WITHOUT ROWID;CREATE INDEX IF NOT EXISTS member_event_group_lookup ON member_event_groups(group_id,stream,offset);");
}

static int write_member_groups(sqlite3_stmt *q, const unsigned char *words, unsigned maximum) {
    for (unsigned group = 1; group <= maximum; group++) {
        GroupBit bit = group_bit(group);
        if (!(record_get32(words + 4 * bit.word) & bit.mask)) {
            continue;
        }
        if (sqlite3_bind_int(q, 3, (int)group) != SQLITE_OK || !insert_record_child(q)) {
            return 0;
        }
    }
    return 1;
}

static int read_member_groups(sqlite3_stmt *q, unsigned char *words, unsigned maximum) {
    int rc;
    while ((rc = sqlite3_step(q)) == SQLITE_ROW) {
        sqlite3_int64 group = sqlite3_column_int64(q, 0);
        if (sqlite3_column_type(q, 0) != SQLITE_INTEGER || group < 1 || group > maximum) {
            return 0;
        }
        GroupBit bit = group_bit((unsigned)group);
        unsigned char *word = words + 4 * bit.word;
        record_put32(word, record_get32(word) | bit.mask);
    }
    return rc == SQLITE_DONE;
}

/* Events without a group mask must still reject unexpected child rows. */
static unsigned group_mask_limit(int event) {
    return event == 'L' ? 32 : event == 'G' ? GROUP_NUMBER_MAX : 0;
}

static unsigned group_mask_offset(int event) {
    return event == 'L' ? 12 : 8;
}

static int normal_query(const NormalSpec *spec, int writing, char *query, size_t capacity) {
    size_t used = 0;
    if (writing) {
        if (!normal_sql(query, capacity, &used, "INSERT INTO %s VALUES(?,?", spec->table)) {
            return 0;
        }
        for (unsigned i = 0; i < spec->count; i++) {
            if (!normal_sql(query, capacity, &used, ",?")) {
                return 0;
            }
        }
        return normal_sql(query, capacity, &used, ")");
    }
    for (unsigned i = 0; i < spec->count; i++) {
        if (!normal_sql(query, capacity, &used, "%s%s", i ? "," : "SELECT ",
                        spec->fields[i].name)) {
            return 0;
        }
    }
    return normal_sql(query, capacity, &used, " FROM %s WHERE stream=? AND offset=?", spec->table);
}

/* Validate the exact byte representation before inserting. Membership bits
 * belong to the group relation and must not hide nonzero reserved bits. */
static int normal_insert(sqlite3_stmt *q, const NormalSpec *spec, int kind, int event,
                         const unsigned char *attributes) {
    unsigned char canonical[128] = {0};
    if (spec->bytes > sizeof(canonical)) {
        return 0;
    }
    if (kind != 1) {
        canonical[0] = (unsigned char)event;
    }
    for (unsigned i = 0; i < spec->count; i++) {
        const NormalField *field = &spec->fields[i];
        uint64_t value = 0;
        for (unsigned j = 0; j < field->width; j++) {
            value |= (uint64_t)attributes[field->at + j] << (8 * j);
        }
        if (value > INT64_MAX ||
            sqlite3_bind_int64(q, (int)i + 3, (sqlite3_int64)value) != SQLITE_OK) {
            return 0;
        }
        memcpy(canonical + field->at, attributes + field->at, field->width);
    }
    if (kind == 3 && event == 'L') {
        memcpy(canonical + 12, attributes + 12, 4);
    } else if (kind == 3 && event == 'G') {
        if (record_get32(attributes + 20) > 15) {
            return 0;
        }
        memcpy(canonical + 8, attributes + 8, 16);
    }
    return !memcmp(canonical, attributes, spec->bytes) && sqlite3_step(q) == SQLITE_DONE;
}

static int normal_select(sqlite3_stmt *q, const NormalSpec *spec, int kind, int event,
                         unsigned char *attributes) {
    int rc = sqlite3_step(q);
    memset(attributes, 0, spec->bytes);
    if (kind != 1) {
        attributes[0] = (unsigned char)event;
    }
    if (rc != SQLITE_ROW) {
        return 0;
    }
    for (unsigned i = 0; i < spec->count; i++) {
        const NormalField *field = &spec->fields[i];
        if (sqlite3_column_type(q, (int)i) != SQLITE_INTEGER) {
            return 0;
        }
        sqlite3_int64 value = sqlite3_column_int64(q, (int)i);
        if (value < 0 ||
            (field->width < 8 && (uint64_t)value >= (UINT64_C(1) << (8 * field->width)))) {
            return 0;
        }
        for (unsigned j = 0; j < field->width; j++) {
            attributes[field->at + j] = (unsigned char)((uint64_t)value >> (8 * j));
        }
    }
    return 1;
}

static sqlite3_stmt *prepare_normal_stream(Store *s, const NormalSpec *spec, int writing) {
    char query[1024];
    return normal_query(spec, writing, query, sizeof(query)) ? prepare_record_stream(s, query)
                                                             : NULL;
}

static int write_normal_fields(Store *s, sqlite3_int64 offset, int event, const unsigned char *a,
                               size_t bytes) {
    const NormalSpec *spec = normal_spec(s->kind, event);
    if (!spec || bytes != spec->bytes) {
        return 0;
    }
    sqlite3_stmt *q = prepare_normal_stream(s, spec, 1);
    int ok = bind_record_offset(q, offset) && normal_insert(q, spec, s->kind, event, a);
    sqlite3_finalize(q);
    if (!ok || s->kind != 3) {
        return ok;
    }
    q = prepare_record_at(s, offset, "INSERT INTO member_event_groups VALUES(?,?,?)");
    ok = q && write_member_groups(q, a + group_mask_offset(event), group_mask_limit(event));
    sqlite3_finalize(q);
    return ok;
}

static int read_normal_fields(RecordReader *reader, sqlite3_int64 offset, int event,
                              unsigned char *a, size_t *bytes) {
    Store *s = reader->store;
    const NormalSpec *spec = normal_spec(s->kind, event);
    if (!spec) {
        return 0;
    }
    *bytes = spec->bytes;
    /* The descriptors are static. Keep just the last layout, even when
     * adjacent events use different codes for the same columns. */
    if (reader->layout != spec) {
        sqlite3_finalize(reader->attributes);
        reader->attributes = prepare_normal_stream(s, spec, 0);
        reader->layout = reader->attributes ? spec : NULL;
    }
    sqlite3_stmt *q = reader->attributes;
    if (!bind_record_offset(q, offset)) {
        return 0;
    }
    int ok = normal_select(q, spec, s->kind, event, a);
    if (sqlite3_reset(q) != SQLITE_OK) {
        return 0;
    }
    if (!ok || s->kind != 3) {
        return ok;
    }
    const char *query =
        "SELECT group_id FROM member_event_groups WHERE stream=? AND offset=? ORDER BY group_id";
    q = read_children_at(reader, offset, query);
    if (!q) {
        return 0;
    }
    ok = read_member_groups(q, a + group_mask_offset(event), group_mask_limit(event));
    return sqlite3_reset(q) == SQLITE_OK && ok;
}
