/* Independent canonical journal fixtures, not generated from field descriptors. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include <openssl/evp.h>
#include "storage_codec_fixture.h"

static sqlite3 *db;
static const char *prefix;
static void save(Store *s, unsigned char *r, size_t n, FILE *raw) {
    if (s->kind == 17) {
        unsigned out = 0;
        assert(EVP_Digest(r, 608, r + 608, &out, EVP_sha256(), NULL) && out == 32);
    } else {
        record_put32(r + n - 4, event_sum(r, n));
    }
    assert(sql(db, "BEGIN IMMEDIATE"));
    if (!row_insert(s, s->length, r, n)) {
        fprintf(stderr, "insert kind=%d event=%c at=%lld\n", s->kind, r[0], (long long)s->length);
        abort();
    }
    assert(sql(db, "COMMIT"));
    s->row_bytes = 0;
    assert(row_load(s, s->length) && s->row_bytes == n && !memcmp(s->row_cache, r, n));
    if (raw) {
        assert(fwrite(r, 1, n, raw) == n);
    }
    s->length += (sqlite3_int64)n;
    unsigned char block[4096];
    assert(row_block(s, (s->length - 1) / 4096, block));
}
static FILE *stream(Store *s, int kind, const char *magic) {
    memset(s, 0, sizeof(*s));
    s->db = db;
    s->id = kind;
    s->kind = kind;
    s->length = 8;
    char query[256];
    snprintf(
        query, sizeof(query),
        "INSERT INTO streams VALUES(%d);INSERT INTO record_streams VALUES(%d,%d,CAST('%s' AS BLOB));",
        kind, kind, kind, magic);
    assert(sql(db, query));
    assert(row_kind(s) == kind);
    if (!prefix) {
        return NULL;
    }
    char path[4096];
    snprintf(path, sizeof(path), "%s-%d.raw", prefix, kind);
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fwrite(magic, 1, 8, f) == 8);
    return f;
}
/* A symmetric encoder/decoder error can pass a byte round trip. Also check the
 * group numbers visible to queries, independently of the bit layout helpers. */
static void member_group_numbers(void) {
    static const int expected[] = {1, 32, 1, 32, 33, 96, 100};
    sqlite3_stmt *q = NULL;
    const char *query =
        "SELECT offset,group_id FROM member_event_groups WHERE stream=3 ORDER BY offset,group_id";
    assert(sqlite3_prepare_v2(db, query, -1, &q, NULL) == SQLITE_OK);
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        assert(sqlite3_step(q) == SQLITE_ROW);
        assert(sqlite3_column_int64(q, 0) == (i < 2 ? 520 : 776));
        assert(sqlite3_column_int64(q, 1) == expected[i]);
    }
    assert(sqlite3_step(q) == SQLITE_DONE);
    assert(sqlite3_finalize(q) == SQLITE_OK);
}

/* Check each physical bit against the one-based SQL group number. Use a
 * fresh savepoint so out-of-range G bits cannot leave a parent for the next case. */
static void member_group_bits(Store *s, unsigned char event, unsigned bits) {
    const char *query = "SELECT group_id FROM member_event_groups WHERE stream=3 AND offset=?";
    for (unsigned group = 0; group <= bits; group++) {
        unsigned char row[128] = {event};
        row[4] = 7;
        row[event == 'L' ? 16 : 24] = 1;
        if (group) {
            unsigned start = event == 'L' ? 12 : 8;
            row[start + (group - 1) / 8] = (unsigned char)(1u << ((group - 1) % 8));
        }
        record_put32(row + 124, event_sum(row, sizeof(row)));
        assert(sql(db, "SAVEPOINT membership"));
        assert(row_insert(s, s->length, row, sizeof(row)) == (group <= 100));
        if (group <= 100) {
            sqlite3_stmt *q = NULL;
            assert(sqlite3_prepare_v2(db, query, -1, &q, NULL) == SQLITE_OK);
            assert(sqlite3_bind_int64(q, 1, s->length) == SQLITE_OK);
            if (group) {
                assert(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == (int)group);
            }
            assert(sqlite3_step(q) == SQLITE_DONE && sqlite3_finalize(q) == SQLITE_OK);
            s->row_bytes = 0;
            assert(row_load(s, s->length) && s->row_bytes == sizeof(row));
            assert(!memcmp(s->row_cache, row, sizeof(row)));
        }
        assert(sql(db, "ROLLBACK TO membership;RELEASE membership"));
        assert(!sqlite3_next_stmt(db, NULL));
        s->row_bytes = 0;
    }
}

/* Stop after three groups, then let save() retry the same member event. */
static void interrupted_groups(Store *s, unsigned char *r, size_t n) {
    record_put32(r + n - 4, event_sum(r, n));
    assert(sql(db, "BEGIN IMMEDIATE;"
                   "CREATE TRIGGER stop_group BEFORE INSERT ON member_event_groups "
                   "WHEN NEW.group_id=96 BEGIN SELECT RAISE(ABORT,'group 96'); END"));
    assert(!row_insert(s, s->length, r, n));
    assert(!sqlite3_next_stmt(db, NULL));
    sqlite3_stmt *q = NULL;
    const char *count = "SELECT count(*) FROM member_event_groups WHERE stream=3 AND offset=?";
    assert(sqlite3_prepare_v2(db, count, -1, &q, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(q, 1, s->length) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == 3);
    assert(sqlite3_reset(q) == SQLITE_OK);
    assert(sql(db, "ROLLBACK"));
    assert(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == 0);
    assert(sqlite3_finalize(q) == SQLITE_OK);
}

/* Exercise a single block across shared layouts and different or absent masks. */
static void member_block_recovery(Store *s) {
    static const char *damage[] = {
        /* Missing second row of each shared layout (AJ, LV and Dd). */
        "DELETE FROM member_registration WHERE stream=3 AND offset=136",
        "DELETE FROM member_level WHERE stream=3 AND offset=648",
        ("DELETE FROM member_draft WHERE stream=3 AND offset=(SELECT max(offset) FROM "
         "member_draft WHERE stream=3)"),
        "INSERT INTO member_event_groups VALUES(3,520,33)", /* outside the L mask */
        "INSERT INTO member_event_groups VALUES(3,648,1)",  /* V has no mask */
        "DELETE FROM member_event_groups WHERE stream=3 AND offset=776 AND group_id=100",
        "INSERT INTO member_event_groups VALUES(3,904,1)", /* g follows G */
    };
    unsigned char expected[BLOCK], out[BLOCK];
    assert(s->length <= BLOCK && row_block(s, 0, expected));
    for (size_t i = 0; i < sizeof(damage) / sizeof(damage[0]); i++) {
        assert(sql(db, "SAVEPOINT bad_member"));
        assert(sql(db, damage[i]) && sqlite3_changes(db) == 1);
        s->row_bytes = 0;
        assert(!row_block(s, 0, out));
        assert(!s->row_bytes && !sqlite3_next_stmt(db, NULL));
        assert(sql(db, "ROLLBACK TO bad_member;RELEASE bad_member"));
        assert(row_block(s, 0, out) && !memcmp(out, expected, BLOCK));
        assert(!sqlite3_next_stmt(db, NULL));
    }
}

/* Repeat the same offset with the same writer. The second INSERT succeeds,
 * but a trigger changes the stored row. Neither the caller's cached row nor
 * the previous verification can satisfy this read. */
static void verify_rewritten_row(Store *s, sqlite3_int64 at, const char *remove,
                                 const char *trigger) {
    unsigned char original[640];
    assert(row_load(s, at) && s->row_at == at && s->row_bytes <= sizeof(original));
    size_t bytes = s->row_bytes;
    memcpy(original, s->row_cache, bytes);

    RecordWriter writer = {.store = s};
    assert(sql(db, "SAVEPOINT rewrite"));
    assert(sql(db, remove) && sqlite3_changes(db) == 1);
    assert(write_record(&writer, at, original, bytes));
    assert(sql(db, remove) && sqlite3_changes(db) == 1);
    assert(sql(db, trigger));
    assert(!write_record(&writer, at, original, bytes));
    close_record_writer(&writer);
    assert(!sqlite3_next_stmt(db, NULL));
    assert(s->row_at == at && s->row_bytes == bytes && !memcmp(s->row_cache, original, bytes));
    assert(sql(db, remove) && sqlite3_changes(db) == 1);
    assert(sql(db, "ROLLBACK TO rewrite; RELEASE rewrite"));
    s->row_bytes = 0;
    assert(row_load(s, at) && s->row_bytes == bytes && !memcmp(s->row_cache, original, bytes));
}

static void member_fixtures(void) {
    Store s;
    FILE *raw = stream(&s, 3, "RTMEMB01");
    const char *types = "AJPQLVGgFfXNC MRpDd";
    for (const char *t = types; *t; t++) {
        if (*t == ' ') {
            continue;
        }
        unsigned char r[1152] = {0};
        r[0] = (unsigned char)*t;
        record_put32(r + 4, 7);
        size_t n = 128;
        switch (*t) {
        case 'A':
        case 'J':
            r[1] = *t == 'J';
            memcpy(r + 8, "alice", 5); /* fall through */
        case 'P':
        case 'Q':
            memset(r + 40, 0xa5, 16);
            memset(r + 56, 0x5a, 32);
            record_put32(r + 88, 600000);
            if (*t == 'Q') {
                record_put32(r + 8, 1);
                record_put32(r + 12, 1720000000);
            }
            break;
        case 'L':
            r[8] = 5;
            record_put32(r + 12, 0x80000001u); /* fall through */
        case 'V':
            record_put32(r + 16, 1);
            record_put32(r + 20, 1720000000);
            break;
        case 'G':
            record_put32(r + 8, 0x80000001u);
            record_put32(r + 12, 1);
            record_put32(r + 16, 0x80000000u);
            record_put32(r + 20, 8);
            record_put32(r + 24, 1);
            record_put32(r + 28, 1720000000);
            interrupted_groups(&s, r, n);
            break;
        case 'g':
            record_put32(r + 8, 100);
            record_put32(r + 12, 1);
            record_put32(r + 16, 1720000000);
            break;
        case 'f':
            r[10] = 1;
            r[11] = 15;
            record_put32(r + 12, 132);
            record_put32(r + 16, 50); /* fall through */
        case 'F':
            r[8] = 1;
            r[9] = 1;
            break;
        case 'X':
            r[8] = 3;
            record_put32(r + 12, 1);
            record_put32(r + 16, 1720000000);
            break;
        case 'N':
        case 'C':
            r[8] = 1;
            break;
        case 'M':
            r[8] = 1;
            record_put32(r + 12, 2);
            break;
        case 'R':
            record_put32(r + 8, 12001);
            r[12] = 1;
            break;
        case 'D':
        case 'd':
            n = *t == 'D' ? 1152 : 128;
            r[1] = 1;
            record_put32(r + 8, 1024);
            record_put32(r + 12, 12001);
            record_put32(r + 16, 17);
            record_put32(r + 20, 5);
            record_put32(r + 24, 5);
            memcpy(r + 32, "title", 5);
            memcpy(r + 112, "hello", 5);
            break;
        }
        save(&s, r, n, raw);
    }
    verify_rewritten_row(&s, 520, "DELETE FROM member_records WHERE stream=3 AND offset=520",
                         "CREATE TEMP TRIGGER omit_group AFTER INSERT ON member_event_groups "
                         "BEGIN DELETE FROM member_event_groups WHERE stream=NEW.stream AND "
                         "offset=NEW.offset AND group_id=NEW.group_id; END");
    member_group_bits(&s, 'L', 32);
    member_group_bits(&s, 'G', 128);
    puts("PASS: empty membership and all L and G bits in normalized rows");
    member_group_numbers();
    member_block_recovery(&s);
    assert(sql(db, "INSERT INTO member_event_groups VALUES(3,520,2)")); /* L event */
    s.row_bytes = 0;
    assert(!row_load(&s, 520)); /* checksum detects relation tampering */
    assert(sql(db, "DELETE FROM member_event_groups WHERE offset=520 AND group_id=2"));
    if (raw) {
        fclose(raw);
    }
    free(s.row_cache);
}
static void article_fixtures(void) {
    Store s;
    FILE *raw = stream(&s, 1, "RTBOARD5");
    for (unsigned large = 0; large < 2; large++) {
        size_t body = large ? 262144 : 5, n = large ? 144 + body : 1168;
        unsigned char *r = calloc(1, n);
        assert(r);
        record_put32(r, large ? 0x80000002u : 1);
        record_put32(r + 4, large ? 1 : 0);
        record_put32(r + 8, 5);
        record_put32(r + 12, (uint32_t)body);
        memcpy(r + 16, "title", 5);
        memset(r + 96, 'x', body);
        record_put32(r + n - 48, 1720000000);
        memcpy(r + n - 40, "alice", 5);
        record_put32(r + n - 8, 1024);
        save(&s, r, n, raw);
        free(r);
    }
    if (raw) {
        fclose(raw);
    }
    free(s.row_cache);
}

/* Inspect the SQL columns independently of the reader. A symmetric column
 * swap must not pass just because the serialized record still round-trips. */
static void check_vault_columns(sqlite3_int64 offset, int column, const unsigned char *value,
                                int bytes) {
    const char *query = "SELECT name,description,publisher,category,actor,text FROM vault_records "
                        "WHERE stream=17 AND offset=?";
    sqlite3_stmt *q = NULL;
    assert(sqlite3_prepare_v2(db, query, -1, &q, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(q, 1, offset) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW);
    for (int i = 0; i < 6; i++) {
        assert(sqlite3_column_type(q, i) == SQLITE_TEXT);
        assert(sqlite3_column_bytes(q, i) == (i == column ? bytes : 0));
        if (i == column) {
            assert(!memcmp(sqlite3_column_blob(q, i), value, (size_t)bytes));
        }
    }
    assert(sqlite3_finalize(q) == SQLITE_OK);
}

static void vault_text_limits(Store *s) {
    static const struct {
        unsigned char tag;
        int length_at;
        int text_at;
        int bytes;
    } cases[] = {
        {'A', 52, 60, 100},  {'R', 56, 188, 240}, {'D', 524, 444, 79},
        {'r', 528, 532, 48}, {'B', 16, 24, 79},   {'i', 20, 104, 240},
    };
    for (int i = 0; i < 6; i++) {
        unsigned char r[640] = {0};
        r[0] = cases[i].tag;
        unsigned char *text = r + cases[i].text_at;
        int bytes = cases[i].bytes;
        record_put32(r + cases[i].length_at, (uint32_t)bytes);
        memset(text, 'a' + i, (size_t)bytes);
        unsigned digest = 0;
        assert(EVP_Digest(r, 608, r + 608, &digest, EVP_sha256(), NULL) && digest == 32);
        assert(sql(db, "SAVEPOINT vault_text"));
        assert(row_insert(s, s->length, r, sizeof(r)));
        check_vault_columns(s->length, i, text, bytes);
        s->row_bytes = 0;
        assert(row_load(s, s->length) && !memcmp(s->row_cache, r, sizeof(r)));
        assert(sql(db, "ROLLBACK TO vault_text"));
        record_put32(r + cases[i].length_at, (uint32_t)bytes + 1);
        text[bytes] = 'x';
        assert(EVP_Digest(r, 608, r + 608, &digest, EVP_sha256(), NULL) && digest == 32);
        assert(!row_insert(s, s->length, r, sizeof(r)));
        assert(sql(db, "ROLLBACK TO vault_text;RELEASE vault_text"));
        assert(!sqlite3_next_stmt(db, NULL));
        s->row_bytes = 0;
    }
    /* Nonempty data in unused SQL columns must not disappear on reconstruction. */
    assert(sql(db, "SAVEPOINT unused;UPDATE vault_records SET category='a' WHERE offset=8"));
    assert(sqlite3_changes(db) == 1 && !row_load(s, 8));
    assert(sql(db, "ROLLBACK TO unused;UPDATE vault_records SET actor='x' WHERE offset=8"));
    assert(sqlite3_changes(db) == 1 && !row_load(s, 8));
    assert(sql(db, "ROLLBACK TO unused;UPDATE vault_records SET name='x' WHERE offset=8+5*640"));
    assert(sqlite3_changes(db) == 1 && !row_load(s, 8 + 5 * 640));
    assert(sql(db, "ROLLBACK TO unused;RELEASE unused"));
    assert(!sqlite3_next_stmt(db, NULL));
    puts("PASS: vault text columns, byte limits and unused fields");
}

/* Keep the codec's tag set independent from the live state machine.
 * An empty category is legal even with a lowercase file tag. */
static void vault_tag_boundaries(Store *s) {
    assert(row_size(17, NULL) == 640);
    for (unsigned tag = 0; tag <= 255; ++tag) {
        unsigned char row[640] = {0};
        row[0] = (unsigned char)tag;
        record_put32(row + 4, 29);
        int file = tag && strchr("ADRar", (int)tag);
        int accepted = file || (tag && strchr("BnoijkpvCHPXESFOTNQ", (int)tag));
        if (file) {
            record_put32(row + 8, UINT32_MAX);
            record_put64(row + 12, UINT64_C(4294967299));
            memset(row + 20, 0x5a, 32);
        } else {
            record_put64(row + 8, UINT64_C(4294967299));
        }
        unsigned digest = 0;
        assert(EVP_Digest(row, 608, row + 608, &digest, EVP_sha256(), NULL) && digest == 32);
        assert(sql(db, "SAVEPOINT tag"));
        assert(!row_insert(s, s->length, row, sizeof(row) - 1));
        assert(row_insert(s, s->length, row, sizeof(row)) == accepted);
        if (accepted) {
            s->row_bytes = 0;
            assert(row_load(s, s->length + 639) && s->row_bytes == sizeof(row));
            assert(!memcmp(s->row_cache, row, sizeof(row)));
            assert(sql(db, "UPDATE vault_records SET checksum=zeroblob(32) WHERE file_id=29"));
            assert(sqlite3_changes(db) == 1);
            s->row_bytes = 0;
            assert(!row_load(s, s->length));
        }
        assert(sql(db, "ROLLBACK TO tag;RELEASE tag"));
        assert(!sqlite3_next_stmt(db, NULL));
        s->row_bytes = 0;
    }
    puts("PASS: all 256 vault tags, wide timestamps, short rows and invalid checksums");
}

static void vault_fixtures(void) {
    Store s;
    FILE *raw = stream(&s, 17, "LNVLT001");
    const char *types = "ADRarBnoijkpvCHPXESFOTNQ";
    for (const char *t = types; *t; t++) {
        unsigned char r[640] = {0};
        r[0] = (unsigned char)*t;
        record_put32(r + 4, 1);
        if (strchr("ADRar", *t)) {
            record_put32(r + 8, 1073741824);
            record_put32(r + 12, 1720000000);
            memset(r + 20, 0xab, 32);
            record_put32(r + 52, 8);
            record_put32(r + 56, 4);
            memcpy(r + 60, "test.txt", 8);
            memcpy(r + 188, "text", 4);
            memcpy(r + 444, "alice", 5);
            record_put32(r + 524, 5);
            if (*t == 'a' || *t == 'r') {
                record_put32(r + 528, 3);
                memcpy(r + 532, "a/b", 3);
            }
        } else {
            record_put32(r + 8, 1720000000);
            record_put32(r + 16, 5);
            record_put32(r + 20, 4);
            memcpy(r + 24, "alice", 5);
            memcpy(r + 104, "text", 4);
        }
        save(&s, r, sizeof(r), raw);
    }
    verify_rewritten_row(&s, 8, "DELETE FROM vault_records WHERE stream=17 AND offset=8",
                         "CREATE TEMP TRIGGER change_name AFTER INSERT ON vault_records "
                         "BEGIN UPDATE vault_records SET name='changed' WHERE stream=NEW.stream "
                         "AND offset=NEW.offset; END");
    vault_tag_boundaries(&s);
    vault_text_limits(&s);
    assert(sql(db, "UPDATE vault_records SET name='corrupt' WHERE offset=8"));
    s.row_bytes = 0;
    assert(!row_load(&s, 8));
    assert(sql(db, "UPDATE vault_records SET name='test.txt' WHERE offset=8"));
    if (raw) {
        fclose(raw);
    }
    free(s.row_cache);
}
/* Corrupt one column at a time. Roll back each change, then reconstruct the
 * same record again without resetting the cache left by the failed read. */
static void reject_record_columns(void) {
    static const struct {
        int kind;
        const char *change;
    } cases[] = {
        {1, "UPDATE article_records SET record_id=4294967297 WHERE offset=8"},
        {1, "UPDATE article_records SET created_at=-1 WHERE offset=8"},
        {1, "UPDATE article_records SET event_type=1 WHERE offset=8"},
        {1, "UPDATE article_records SET title=zeroblob(81) WHERE offset=8"},
        {1, "UPDATE article_records SET length=128 WHERE offset=8"},
        {3, "UPDATE member_records SET login=zeroblob(33) WHERE offset=8"},
        {3, "UPDATE member_records SET salt=zeroblob(15) WHERE offset=8"},
        {3, "UPDATE member_records SET password_hash=zeroblob(31) WHERE offset=8"},
        {3, "UPDATE member_records SET attributes=zeroblob(1) WHERE offset=8"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        Store store = {.db = db, .id = cases[i].kind, .kind = cases[i].kind};
        assert(sql(db, "SAVEPOINT bad_column"));
        assert(sql(db, cases[i].change) && sqlite3_changes(db) == 1);
        assert(!row_load(&store, 8) && !store.row_bytes);
        assert(!sqlite3_next_stmt(db, NULL));
        assert(sql(db, "ROLLBACK TO bad_column;RELEASE bad_column"));
        assert(row_load(&store, 8) && store.row_at == 8 && store.row_bytes);
        assert(!sqlite3_next_stmt(db, NULL));
        free(store.row_cache);
    }
}

/* Exercise the normalized attributes independently of the enclosing record checksum. */
static void field_limits(void) {
    const NormalSpec *spec = normal_spec(3, 'Q');
    assert(spec);
    for (int writing = 0; writing <= 1; writing++) {
        char query[1024], exact[1024];
        assert(normal_query(spec, writing, query, sizeof(query)));
        size_t needed = strlen(query) + 1;
        assert(normal_query(spec, writing, exact, needed) && !strcmp(query, exact));
        for (size_t cap = 0; cap < needed; cap++) {
            exact[cap] = '#';
            assert(!normal_query(spec, writing, exact, cap) && exact[cap] == '#');
        }
    }
    Store s = {.db = db, .id = 3, .kind = 3};
    unsigned char attrs[128] = {'Q'}, copy[128] = {0};
    size_t bytes = sizeof(attrs);
    /* The fourth member fixture is a password reset. Only its child is replaced. */
    const sqlite3_int64 at = 8 + 3 * 128;
    assert(sql(db, "BEGIN IMMEDIATE;DELETE FROM member_password_reset WHERE stream=3"));
    assert(sqlite3_changes(db) == 1);
    RecordWriter writer = {.store = &s};
    record_put32(attrs + 8, UINT32_MAX);
    record_put32(attrs + 12, UINT32_MAX);
    record_put32(attrs + 16, 0x80000000u);
    assert(!write_normal_fields(&writer, at, 'Q', attrs, bytes));
    record_put32(attrs + 16, 0x7fffffffu);
    attrs[123] = 1;
    assert(!write_normal_fields(&writer, at, 'Q', attrs, bytes));
    attrs[123] = 0;
    bytes--;
    assert(!write_normal_fields(&writer, at, 'Q', attrs, bytes) && bytes == 127);
    bytes++;
    assert(write_normal_fields(&writer, at, 'Q', attrs, bytes));
    close_record_writer(&writer);
    bytes = 0;
    RecordReader reader = {.store = &s};
    assert(read_normal_fields(&reader, at, 'Q', copy, &bytes));
    assert(bytes == sizeof(attrs) && !memcmp(attrs, copy, bytes));
    assert(!read_normal_fields(&reader, at + 1, 'Q', copy, &bytes));
    close_record_reader(&reader);
    assert(sql(db, "ROLLBACK"));
    assert(sqlite3_next_stmt(db, NULL) == NULL);
}

static void fault_tests(void) {
    Store s = {.db = db, .id = 3, .kind = 3, .length = 99999};
    unsigned char r[128] = {0};
    r[0] = 'N';
    record_put32(r + 4, 1);
    record_put32(r + 124, event_sum(r, 128));
    assert(sql(
        db,
        "CREATE TRIGGER full BEFORE INSERT ON member_mail_notice BEGIN SELECT RAISE(ABORT,'disk full fixture'); END;BEGIN IMMEDIATE"));
    assert(!row_insert(&s, s.length, r, 128));
    assert(sql(db, "ROLLBACK;DROP TRIGGER full"));
    assert(!row_load(&s, s.length));
    free(s.row_cache);
    s.row_cache = NULL;
    assert(!sql(db, "INSERT INTO member_event_groups VALUES(3,99999,1)"));
    assert(!sql(db, "INSERT INTO member_event_groups VALUES(3,520,101)"));
    assert(sql(db, "BEGIN IMMEDIATE"));
    r[1] = 42;
    record_put32(r + 124, event_sum(r, 128));
    assert(!row_insert(&s, s.length, r, 128));
    assert(sql(db, "ROLLBACK"));
    /* Actual SQLITE_FULL through the record codec, not a timeout or mock. */
    sqlite3_stmt *q = NULL;
    assert(sqlite3_prepare_v2(db, "PRAGMA page_count", -1, &q, NULL) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW);
    int pages = sqlite3_column_int(q, 0);
    sqlite3_finalize(q);
    char limit[100];
    snprintf(limit, sizeof(limit), "PRAGMA max_page_count=%d", pages);
    assert(sql(db, limit));
    unsigned char *large = calloc(1, 262288);
    assert(large);
    record_put32(large, 0x80000003u);
    record_put32(large + 8, 5);
    record_put32(large + 12, 262144);
    memcpy(large + 16, "title", 5);
    memset(large + 96, 'z', 262144);
    record_put32(large + 262284, event_sum(large, 262288));
    Store article = {.db = db, .id = 1, .kind = 1};
    assert(sql(db, "BEGIN IMMEDIATE"));
    assert(!row_insert(&article, 999999, large, 262288));
    assert(sqlite3_errcode(db) == SQLITE_FULL);
    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    free(large);
    assert(sql(db, "PRAGMA max_page_count=2147483646"));
    assert(sqlite3_prepare_v2(db, "SELECT count(*) FROM article_records WHERE offset=999999", -1,
                              &q, NULL) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == 0);
    sqlite3_finalize(q);
}
int main(int argc, char **argv) {
    if (argc == 2) {
        prefix = argv[1];
    }
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    storage_version = 5;
    structured_requested = 1;
    assert(structured_requested && !strcmp(record_kinds[4].magic, "LNPROF01"));
    assert(stream_kind((const unsigned char *)"LNPROF01", 3) == 4);
    assert(sql(
        db,
        "PRAGMA foreign_keys=ON;CREATE TABLE streams(id INTEGER PRIMARY KEY);CREATE TABLE blocks(stream INTEGER,number INTEGER,value BLOB);CREATE TABLE storage_meta(id INTEGER PRIMARY KEY,version INTEGER);INSERT INTO storage_meta VALUES(1,5)"));
    assert(row_schema(db));
    member_fixtures();
    article_fixtures();
    vault_fixtures();
    reject_record_columns();
    field_limits();
    fault_tests();
    if (prefix) {
        char path[4096];
        snprintf(path, sizeof(path), "%s.sqlite", prefix);
        sqlite3 *out = NULL;
        assert(sqlite3_open(path, &out) == SQLITE_OK);
        sqlite3_backup *copy = sqlite3_backup_init(out, "main", db, "main");
        assert(copy);
        assert(sqlite3_backup_step(copy, -1) == SQLITE_DONE);
        assert(sqlite3_backup_finish(copy) == SQLITE_OK);
        sqlite3_close(out);
    }
    assert(sql(db, "DELETE FROM streams"));
    sqlite3_stmt *q = NULL;
    assert(
        sqlite3_prepare_v2(
            db,
            "SELECT (SELECT count(*) FROM member_event_groups)+(SELECT count(*) FROM member_password_reset)+(SELECT count(*) FROM vault_records)",
            -1, &q, NULL) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == 0);
    sqlite3_finalize(q);
    sqlite3_close(db);
    puts(
        "PASS schema 5: every member event, groups, maximum article, vault events, corruption, rollback, cascade");
    return 0;
}
