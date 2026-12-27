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

/* Decode each little-endian word once. Insert from the lowest group upward
 * and stop at the first failed child, as for a single legacy word. */
static int write_member_groups(sqlite3_stmt *q, const unsigned char *words, unsigned maximum) {
    for (unsigned first = 1; first <= maximum; first += 32, words += 4) {
        uint32_t bits = record_get32(words);
        for (unsigned group = first; bits && group <= maximum; group++, bits >>= 1) {
            if (!(bits & 1)) {
                continue;
            }
            if (sqlite3_bind_int(q, 3, (int)group) != SQLITE_OK || !insert_record_child(q)) {
                return 0;
            }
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

/* Events without a group mask still query the child table and reject every row. */
typedef struct {
    unsigned offset;
    unsigned maximum;
} MemberGroupField;

static MemberGroupField member_group_field(int event) {
    _Static_assert(GROUP_NUMBER_MAX == 100, "RTMEMB01 G and member_event_groups limits");
    if (event == 'L') {
        return (MemberGroupField){MEMBER_LEVEL_GROUP_OFFSET, 32};
    }
    if (event == 'G') {
        return (MemberGroupField){MEMBER_GROUP_OFFSET, GROUP_NUMBER_MAX};
    }
    return (MemberGroupField){0, 0};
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
    if (kind == 3) {
        MemberGroupField groups = member_group_field(event);
        if (event == 'G' && !member_frame_groups_valid(attributes)) {
            return 0;
        }
        size_t bytes = 4 * ((groups.maximum + 31) / 32);
        memcpy(canonical + groups.offset, attributes + groups.offset, bytes);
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

/* The descriptors are static. Retain the last layout only. A relation
 * belongs exclusively to a reader or a writer for its entire lifetime. */
static sqlite3_stmt *normal_statement_at(Store *s, RecordRelations *relations,
                                         const NormalSpec *spec, int writing,
                                         sqlite3_int64 offset) {
    if (relations->layout != spec) {
        char query[1024];
        if (!normal_query(spec, writing, query, sizeof(query))) {
            return NULL;
        }
        sqlite3_finalize(relations->attributes);
        relations->attributes = prepare_record_stream(s, query);
        relations->layout = relations->attributes ? spec : NULL;
    }
    return bind_record_offset(relations->attributes, offset) ? relations->attributes : NULL;
}

static int write_normal_fields(RecordWriter *writer, sqlite3_int64 offset, int event,
                               const unsigned char *a, size_t bytes) {
    Store *s = writer->store;
    const NormalSpec *spec = normal_spec(s->kind, event);
    if (!spec || bytes != spec->bytes) {
        return 0;
    }
    sqlite3_stmt *q = normal_statement_at(s, &writer->relations, spec, 1, offset);
    if (!q) {
        return 0;
    }
    /* All attributes are integers, and every column is rebound per row. */
    int ok = normal_insert(q, spec, s->kind, event, a);
    if (sqlite3_reset(q) != SQLITE_OK || !ok) {
        return 0;
    }
    if (s->kind != 3) {
        return 1;
    }
    const char *query = "INSERT INTO member_event_groups VALUES(?,?,?)";
    q = record_children_at(s, &writer->relations, offset, query);
    MemberGroupField groups = member_group_field(event);
    return q && write_member_groups(q, a + groups.offset, groups.maximum);
}

static int read_normal_fields(RecordReader *reader, sqlite3_int64 offset, int event,
                              unsigned char *a, size_t *bytes) {
    Store *s = reader->store;
    const NormalSpec *spec = normal_spec(s->kind, event);
    if (!spec) {
        return 0;
    }
    *bytes = spec->bytes;
    sqlite3_stmt *q = normal_statement_at(s, &reader->relations, spec, 0, offset);
    if (!q) {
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
    q = record_children_at(s, &reader->relations, offset, query);
    if (!q) {
        return 0;
    }
    MemberGroupField groups = member_group_field(event);
    ok = read_member_groups(q, a + groups.offset, groups.maximum);
    return sqlite3_reset(q) == SQLITE_OK && ok;
}
