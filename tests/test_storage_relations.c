/* Exercise the actual bounded SQL record codec, without a running service. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include <openssl/evp.h>
#include "storage_codec_fixture.h"
#include "record_frame_cases.h"

static int scalar(sqlite3 *db, const char *text) {
    sqlite3_stmt *q = NULL;
    assert(sqlite3_prepare_v2(db, text, -1, &q, NULL) == SQLITE_OK);
    assert(sqlite3_step(q) == SQLITE_ROW);
    int n = sqlite3_column_int(q, 0);
    sqlite3_finalize(q);
    return n;
}
static void record_boundaries(void) {
    unsigned char header[128] = {0};
    record_put32(header + 12, 1024);
    assert(row_size(1, header) == 1168);
    record_put32(header + 12, 1025);
    assert(!row_size(1, header));
    record_put32(header, 0x80000001u);
    assert(row_size(1, header) == 1169);
    header[0] = 'S';
    record_put32(header + 32, 1024);
    assert(row_size(2, header) == 1152);
    record_put32(header + 32, 1025);
    assert(!row_size(2, header));
    header[0] = 's';
    assert(row_size(2, header) == 1153);
    header[0] = 'D';
    record_put32(header + 24, 1024);
    assert(row_size(3, header) == 1152);
    record_put32(header + 24, 1025);
    assert(!row_size(3, header));
    header[0] = 'd';
    assert(row_size(3, header) == 1141);
}

static void article_and_draft_frames(void) {
    unsigned char row[128] = {0};
    for (size_t i = 0; i < sizeof(frame_cases) / sizeof(frame_cases[0]); ++i) {
        record_put32(row + 12, frame_cases[i].body);
        record_put32(row, 1);
        assert(row_size(1, row) == frame_cases[i].article_fixed);
        record_put32(row, 0x80000001u);
        assert(row_size(1, row) == frame_cases[i].article_compact);
        record_put32(row + 24, frame_cases[i].body);
        row[0] = 'D';
        assert(row_size(3, row) == frame_cases[i].draft_fixed);
        row[0] = 'd';
        assert(row_size(3, row) == frame_cases[i].draft_compact);
        /* This field is not a length for other member events. */
        row[0] = 'A';
        assert(row_size(3, row) == 128);
    }
}

static void mail_record_boundaries(void) {
    unsigned char header[128] = {0};
    const unsigned char legacy[] = {0, 'S', 'G', 'W', 'R', 'D', 'C', 'A'};
    for (size_t i = 0; i < sizeof(legacy); i++) {
        header[0] = legacy[i];
        record_put32(header + 32, 1024);
        assert(row_size(2, header) == 1152);
        record_put32(header + 32, 1025);
        assert(!row_size(2, header));
    }

    /* The codec measures the frame. Mailbox replay validates the command. */
    const char *compact = "swrdctvagux";
    for (const char *p = compact; *p; p++) {
        header[0] = (unsigned char)*p;
        int multiple = *p == 'u' || *p == 'x';
        header[2] = 16;
        unsigned files = multiple ? 16 : (*p == 't' || *p == 'v');
        record_put32(header + 32, 262144);
        assert(row_size(2, header) == 128 + 262144 + 4 * files);
        record_put32(header + 32, 262145);
        assert(!row_size(2, header));
        record_put32(header + 32, 0);
        assert(row_size(2, header) == 128 + 4 * files);
        header[2] = 17;
        assert(row_size(2, header) == (multiple ? 0 : 128 + 4 * files));
    }
}

static void final_partial_block(void) {
    unsigned char cached[BLOCK - 1], out[BLOCK];
    memset(cached, 'z', sizeof(cached));
    Store s = {.length = INT64_MAX,
               .row_at = INT64_MAX - (BLOCK - 1),
               .row_cache = cached,
               .row_bytes = sizeof(cached)};
    assert(row_block(&s, INT64_MAX / BLOCK, out));
    assert(!memcmp(out, cached, sizeof(cached)) && out[BLOCK - 1] == 0);
}

/* Lower the real connection limit for a single write. The caller checks that
 * the original bytes can subsequently be stored at the same offset. */
static void reject_long_text(Store *store, const unsigned char *record, size_t bytes) {
    sqlite3 *db = store->db;
    int limit = sqlite3_limit(db, SQLITE_LIMIT_LENGTH, 256);
    assert(limit >= 4096);
    int before = sqlite3_total_changes(db);
    assert(!row_insert(store, 8, record, bytes));
    assert(sqlite3_total_changes(db) == before);
    assert(!sqlite3_next_stmt(db, NULL));
    sqlite3_limit(db, SQLITE_LIMIT_LENGTH, limit);
}

/* Exercise the codec independently of mailbox authorization. Distinct actor
 * and sender values catch accidental field swaps even across a round trip. */
static void mail_projection(Store *store) {
    sqlite3 *db = store->db;
    unsigned char row[128 + 7 + 8] = {'u', 1, 2};
    record_put32(row + 4, 77);
    record_put32(row + 8, 23);
    record_put32(row + 12, 31);
    record_put32(row + 16, 41);
    record_put32(row + 20, 53);
    record_put32(row + 24, 19);
    record_put32(row + 28, 80);
    record_put32(row + 32, 7);
    record_put64(row + 36, UINT64_C(4294967327));
    memset(row + 44, 'T', 80);
    memcpy(row + 124, "hello\r\n", 7);
    record_put32(row + 131, 301);
    record_put32(row + 135, 113);
    record_put32(row + 139, event_sum(row, sizeof(row)));

    assert(sql(db, "SAVEPOINT mail_projection"));
    assert(row_insert(store, 8, row, sizeof(row)));
    assert(scalar(db, "SELECT count(*) FROM mail_records WHERE stream=1 AND offset=8 "
                      "AND record_id=23 AND actor_id=31 AND sender_id=41 AND recipient_id=53 "
                      "AND parent_id=19 AND created_at=4294967327 AND length(title)=80 "
                      "AND hex(body)='68656C6C6F0D0A'") == 1);
    if (storage_version >= 5) {
        assert(scalar(db, "SELECT count(*) FROM mail_format WHERE sequence=77 "
                          "AND draft_consumed=1 AND attachment_count=2") == 1);
    } else {
        sqlite3_stmt *q = NULL;
        assert(sqlite3_prepare_v2(db, "SELECT attributes FROM mail_records WHERE offset=8", -1, &q,
                                  NULL) == SQLITE_OK);
        assert(sqlite3_step(q) == SQLITE_ROW);
        const unsigned char *attrs = sqlite3_column_blob(q, 0);
        int tail = storage_version >= 4 ? 4 : 12;
        assert(attrs && sqlite3_column_bytes(q, 0) == 44 + tail);
        assert(!memcmp(attrs, row, 8) && record_zero_range(attrs, 8, 44));
        assert(!memcmp(attrs + 44, row + sizeof(row) - tail, tail));
        assert(sqlite3_finalize(q) == SQLITE_OK);
    }
    if (storage_version >= 4) {
        assert(scalar(db, "SELECT count(*) FROM mail_attachments WHERE "
                          "(ordinal=0 AND file_id=301) OR (ordinal=1 AND file_id=113)") == 2);
    }
    assert(row_load(store, 8));
    assert(store->row_bytes == sizeof(row) && !memcmp(store->row_cache, row, sizeof(row)));
    assert(sql(db, "ROLLBACK TO mail_projection;RELEASE mail_projection"));
    store->row_bytes = 0;
}

static void mail_text_retry(Store *store) {
    enum { BODY_BYTES = 512 };
    unsigned char record[128 + BODY_BYTES] = {'s'};
    record_put32(record + 8, 1);
    record_put32(record + 12, 2);
    record_put32(record + 16, 2);
    record_put32(record + 20, 3);
    record_put32(record + 32, BODY_BYTES);
    memset(record + 124, 'm', BODY_BYTES);
    record_put32(record + sizeof(record) - 4, event_sum(record, sizeof(record)));
    assert(sql(store->db, "SAVEPOINT mail_text"));
    reject_long_text(store, record, sizeof(record));
    assert(row_insert(store, 8, record, sizeof(record)));
    assert(row_load(store, 8));
    assert(store->row_bytes == sizeof(record) && !memcmp(store->row_cache, record, sizeof(record)));
    assert(sql(store->db, "ROLLBACK TO mail_text;RELEASE mail_text"));
    store->row_bytes = 0;
}

/* Recompute the checksum after each edit so rejection depends on the reserved
 * byte, not on damage to the checksum. The next valid insert reuses offset 8. */
static void reject_event_padding(Store *store, size_t bytes, size_t text) {
    unsigned char row[4096] = {'X'};
    assert(bytes <= sizeof(row));
    record_put32(row + 4, 1);
    record_put32(row + text - 4, 1);
    row[text] = 'x';
    if (store->kind == 16) {
        row[1] = 1;
        record_put64(row + 340, UINT64_C(4294967297));
        record_put32(row + 348, 42);
    }
    const size_t positions[] = {text + 1, store->kind == 16 ? 339 : 3028,
                                store->kind == 16 ? 352 : 3029, bytes - 5};
    record_put32(row + bytes - 4, event_sum(row, bytes));
    assert(sql(store->db, "SAVEPOINT intact"));
    assert(row_insert(store, 8, row, bytes));
    assert(sql(store->db, "ROLLBACK TO intact;RELEASE intact"));
    int before = sqlite3_total_changes(store->db);
    for (size_t i = 0; i < sizeof(positions) / sizeof(*positions); ++i) {
        row[positions[i]] = 1;
        record_put32(row + bytes - 4, event_sum(row, bytes));
        assert(!row_insert(store, 8, row, bytes));
        assert(sqlite3_total_changes(store->db) == before);
        row[positions[i]] = 0;
    }
    assert(!sqlite3_next_stmt(store->db, NULL));
}

/* Independent wire offsets. A symmetric load/insert mistake can still round-trip. */
static void event_layouts(sqlite3 *db) {
    static const struct {
        int kind;
        const char *table;
        size_t size;
        unsigned actor;
        unsigned target;
        unsigned context;
        unsigned stamp;
        unsigned text;
        unsigned limit;
    } layouts[] = {
        {4, "profile_events", 4096, 8, 12, 0, 16, 28, 3000},
        {5, "board_access_events", 4096, 8, 12, 0, 16, 28, 3000},
        {6, "download_events", 4096, 8, 12, 0, 16, 28, 3000},
        {7, "userlog_events", 4096, 8, 12, 0, 16, 28, 3000},
        {8, "chat_events", 4096, 8, 12, 0, 16, 28, 3000},
        {9, "activity_events", 4096, 8, 12, 0, 16, 28, 3000},
        {10, "board_policy_events", 4096, 8, 12, 0, 16, 28, 3000},
        {11, "catalog_events", 4096, 8, 12, 0, 16, 28, 3000},
        {12, "sigop_events", 4096, 8, 12, 0, 16, 28, 3000},
        {13, "board_move_events", 4096, 8, 12, 0, 16, 28, 3000},
        {14, "userlog_lock_events", 4096, 8, 12, 0, 16, 28, 3000},
        {15, "moderation_events", 32, 16, 8, 12, 20, 0, 0},
        {16, "content_events", 512, 12, 8, 348, 340, 20, 320},
    };
    assert(sql(db, "SAVEPOINT event_test;INSERT INTO streams VALUES(2)"));
    for (unsigned i = 0; i < sizeof(layouts) / sizeof(*layouts); i++) {
        Store store = {.db = db, .id = 2, .kind = layouts[i].kind};
        unsigned char r[4096] = {'X'};
        const size_t n = layouts[i].size;
        assert(row_size((unsigned)store.kind, NULL) == n);
        if (layouts[i].text) {
            reject_event_padding(&store, n, layouts[i].text);
        }
        record_put32(r + 4, 1);
        record_put32(r + layouts[i].actor, 21);
        record_put32(r + layouts[i].target, 42);
        if (layouts[i].context) {
            r[1] = 1;
            record_put32(r + layouts[i].context, 73);
        }
        record_put32(r + layouts[i].stamp, 1);
        record_put32(r + layouts[i].stamp + 4, 2);
        if (layouts[i].text) {
            record_put32(r + layouts[i].text - 4, layouts[i].limit);
            memset(r + layouts[i].text, 'x', layouts[i].limit);
        }
        record_put32(r + n - 4, event_sum(r, n));
        if (layouts[i].text) {
            reject_long_text(&store, r, n);
        }
        assert(row_insert(&store, 8, r, n));
        char query[256];
        snprintf(query, sizeof(query),
                 "SELECT count(*) FROM %s WHERE stream=2 AND actor_id=21 AND target_id=42 "
                 "AND context_id=%d AND created_at=8589934593 AND length(text)=%u",
                 layouts[i].table, layouts[i].context ? 73 : 0, layouts[i].limit);
        assert(scalar(db, query) == 1);
        assert(row_load(&store, 8 + (sqlite3_int64)n - 1));
        assert(store.row_bytes == n && !memcmp(store.row_cache, r, n));
        assert(!row_load(&store, 8 + (sqlite3_int64)n) && !store.row_bytes);
        snprintf(query, sizeof(query), "UPDATE %s SET checksum=checksum+1 WHERE stream=2",
                 layouts[i].table);
        assert(sql(db, query));
        assert(!row_load(&store, 8) && !store.row_bytes);
        if (layouts[i].text) {
            r[layouts[i].text] = 0;
            record_put32(r + n - 4, event_sum(r, n));
            assert(!row_insert(&store, 8 + (sqlite3_int64)n, r, n));
        }
        free(store.row_cache);
    }
    assert(sql(db, "ROLLBACK TO event_test;RELEASE event_test"));
}

/* The last event in the first block continues into the second. A damaged
 * middle row must not leave a partial cache or a reader that prevents repair. */
static void event_blocks(sqlite3 *db) {
    enum { EVENT_BYTES = 32, EVENT_COUNT = 130 };
    Store store = {.db = db, .id = 2, .kind = 15, .length = 8 + EVENT_BYTES * EVENT_COUNT};
    unsigned char expected[2 * BLOCK] = "RTMOD001";
    unsigned char out[BLOCK];
    assert(sql(db, "SAVEPOINT event_blocks;INSERT INTO streams VALUES(2);"
                   "INSERT INTO record_streams VALUES(2,15,CAST('RTMOD001' AS BLOB))"));
    for (unsigned i = 0; i < EVENT_COUNT; i++) {
        unsigned offset = 8 + i * EVENT_BYTES;
        unsigned char *r = expected + offset;
        r[0] = 'X';
        record_put32(r + 4, i + 1);
        record_put32(r + 8, 200 + i);
        record_put32(r + 16, 42);
        record_put64(r + 20, UINT64_C(4294967296) + i);
        record_put32(r + 28, event_sum(r, EVENT_BYTES));
        assert(row_insert(&store, offset, r, EVENT_BYTES));
    }
    assert(sql(db, "SAVEPOINT damage;UPDATE moderation_events SET checksum=0 "
                   "WHERE stream=2 AND sequence=92"));
    assert(sqlite3_changes(db) == 1);
    assert(!row_block(&store, 0, out) && !store.row_bytes);
    assert(!sqlite3_next_stmt(db, NULL));
    assert(sql(db, "ROLLBACK TO damage;RELEASE damage"));
    assert(row_block(&store, 0, out) && !memcmp(out, expected, BLOCK));
    assert(store.row_at == BLOCK - 24 && store.row_bytes == EVENT_BYTES);
    assert(!sqlite3_next_stmt(db, NULL));
    assert(row_block(&store, 1, out) && !memcmp(out, expected + BLOCK, BLOCK));
    assert(!sqlite3_next_stmt(db, NULL));
    assert(sql(db, "ROLLBACK TO event_blocks;RELEASE event_blocks"));
    free(store.row_cache);
}

static const char *output_prefix;
/* The next normal insert reuses this offset and verifies every file ID. */
static void interrupted_attachments(Store *store, sqlite3_int64 at, const unsigned char *r,
                                    size_t n) {
    sqlite3 *db = store->db;
    int before = scalar(db, "SELECT count(*) FROM mail_attachments");
    assert(sql(db, "BEGIN IMMEDIATE;"
                   "CREATE TRIGGER last_file BEFORE INSERT ON mail_attachments "
                   "WHEN NEW.ordinal=15 BEGIN SELECT RAISE(ABORT,'last file'); END"));
    assert(!row_insert(store, at, r, n));
    assert(!sqlite3_next_stmt(db, NULL));
    assert(scalar(db, "SELECT count(*) FROM mail_attachments") == before + 15);
    assert(sql(db, "ROLLBACK"));
    assert(scalar(db, "SELECT count(*) FROM mail_attachments") == before);
    assert(scalar(db, "SELECT count(*) FROM mail_records WHERE record_id=116") == 0);
}

/* Both low words match an existing record at stream 1, offset 8. */
static void wide_attachment_key(sqlite3 *db, const unsigned char *r, size_t n) {
    Store other = {.db = db, .id = INT64_C(4294967297), .kind = 2};
    const sqlite3_int64 at = INT64_C(4294967304);
    assert(sql(db, "BEGIN IMMEDIATE;INSERT INTO streams VALUES(4294967297);"
                   "INSERT INTO record_streams VALUES(4294967297,2,x'4c4e4d41494c3031')"));
    assert(row_insert(&other, at, r, n));
    assert(scalar(db, "SELECT count(*) FROM mail_attachments "
                      "WHERE stream=4294967297 AND offset=4294967304") == 16);
    assert(row_load(&other, at + (sqlite3_int64)n - 1));
    assert(other.row_at == at && other.row_bytes == n && !memcmp(other.row_cache, r, n));
    assert(!sqlite3_next_stmt(db, NULL));
    free(other.row_cache);
    assert(sql(db, "ROLLBACK"));
}

/* A stream without metadata uses the legacy representation. A failed lookup
 * must remain distinguishable from that case, including for wide stream IDs. */
static void stream_lookup(sqlite3 *db) {
    Store store = {.db = db, .id = INT64_C(4294967297), .length = 8};
    unsigned char out[BLOCK];
    assert(sql(db, "SAVEPOINT lookup;INSERT INTO streams VALUES(4294967297)"));
    assert(row_kind(&store) == 0);
    assert(!row_block(&store, 0, out));
    assert(sql(db, "INSERT INTO record_streams VALUES(4294967297,1,CAST('LNWIDE01' AS BLOB))"));
    assert(row_kind(&store) == 1);
    assert(row_block(&store, 0, out) && !memcmp(out, "LNWIDE01", 8));
    assert(sql(db, "DROP TABLE record_streams"));
    assert(row_kind(&store) == -1);
    assert(!row_block(&store, 0, out));
    assert(!sqlite3_next_stmt(db, NULL));
    assert(sql(db, "ROLLBACK TO lookup;RELEASE lookup"));
}

/* Probe the constraints actually installed by each schema. Keep the expected
 * range independent of the codec that generates and reads the table. */
static void stream_kind_range(sqlite3 *db, int version) {
    const int last = version == 2 ? 3 : version == 5 ? 17 : 16;
    Store store = {.db = db, .id = 1};
    assert(sql(db, "SAVEPOINT kinds"));
    for (int kind = 0; kind <= 18; kind++) {
        char query[96];
        snprintf(query, sizeof(query), "INSERT INTO record_streams VALUES(1,%d,zeroblob(8))", kind);
        int valid = kind >= 1 && kind <= last;
        assert(sql(db, query) == valid);
        assert(row_kind(&store) == (valid ? kind : 0));
        assert(sql(db, "ROLLBACK TO kinds"));
    }
    assert(sql(db, "RELEASE kinds"));
}

/* Index names and column order are part of the existing schema. */
static void check_index(sqlite3 *db, const char *table, const char *suffix, const char *columns) {
    char query[256];
    int bytes = snprintf(query, sizeof(query),
                         "SELECT group_concat(name)='%s' FROM "
                         "(SELECT name FROM pragma_index_info('%s_%s') ORDER BY seqno)",
                         columns, table, suffix);
    assert(bytes > 0 && (size_t)bytes < sizeof(query));
    assert(scalar(db, query) == 1);
}

static void stream_indexes(sqlite3 *db, int version) {
    static const char *const tables[] = {
        "article_records",     "mail_records",        "member_records",    "profile_events",
        "board_access_events", "download_events",     "userlog_events",    "chat_events",
        "activity_events",     "board_policy_events", "catalog_events",    "sigop_events",
        "board_move_events",   "userlog_lock_events", "moderation_events", "content_events",
    };
    size_t count = version == 2 ? 3 : sizeof(tables) / sizeof(*tables);
    for (size_t i = 0; i < count; i++) {
        check_index(db, tables[i], "actor", "stream,actor_id,created_at");
        if (i < 3) {
            check_index(db, tables[i], "identity", "stream,record_id");
        } else {
            check_index(db, tables[i], "target", "stream,target_id,created_at");
        }
    }
    int objects = scalar(db, "SELECT count(*) FROM sqlite_master");
    assert(row_schema(db));
    assert(scalar(db, "SELECT count(*) FROM sqlite_master") == objects);
}

/* A valid prefix must not hide a missing format or malformed child list later in the block.
 * The rollback and retry use the same open stream, including its row cache. */
static void mail_block_recovery(Store *store, const unsigned char expected[BLOCK]) {
    static const char *const changes[] = {
        "INSERT INTO mail_attachments VALUES(1,8,0,1)",
        "DELETE FROM mail_attachments WHERE ordinal=3 AND offset="
        "(SELECT offset FROM mail_records WHERE stream=1 AND record_id=108)",
        "DELETE FROM mail_attachments WHERE ordinal=15 AND offset="
        "(SELECT offset FROM mail_records WHERE stream=1 AND record_id=116)",
    };
    const char *missing_format =
        "DELETE FROM mail_format WHERE stream=1 AND offset="
        "(SELECT offset FROM mail_records WHERE stream=1 AND record_id=108)";
    sqlite3 *db = store->db;
    unsigned char block[BLOCK];
    size_t lists = sizeof(changes) / sizeof(*changes);
    for (size_t i = 0; i < lists + (storage_version >= 5); i++) {
        const char *change = i < lists ? changes[i] : missing_format;
        assert(sql(db, "SAVEPOINT bad_list"));
        assert(sql(db, change) && sqlite3_changes(db) == 1);
        assert(!row_block(store, 0, block));
        assert(!store->row_bytes && !sqlite3_next_stmt(db, NULL));
        assert(sql(db, "ROLLBACK TO bad_list;RELEASE bad_list"));
        assert(row_block(store, 0, block) && !memcmp(block, expected, BLOCK));
        assert(!sqlite3_next_stmt(db, NULL));
    }
}

/* The compact article is deliberately unaligned. Verify the columns as well as
 * the reconstructed bytes so that a matching encoder/decoder error cannot hide. */
static void article_projection(sqlite3 *db) {
    Store store = {.db = db, .id = 3, .kind = 1};
    assert(sql(db, "SAVEPOINT article;INSERT INTO streams VALUES(3);"
                   "INSERT INTO record_streams VALUES(3,1,CAST('RTBOARD5' AS BLOB))"));
    sqlite3_int64 offset = 8;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned char row[1168] = {0};
        const size_t n = i ? 149 : sizeof(row);
        record_put32(row, i ? 0x80000002u : 1);
        record_put32(row + 4, i);
        record_put32(row + 8, 5);
        record_put32(row + 12, 5);
        memcpy(row + 16, "title", 5);
        memcpy(row + 96, "abc\r\n", 5);
        record_put64(row + n - 48, UINT64_C(4294967297));
        memset(row + n - 40, 'A', 32);
        record_put32(row + n - 8, 137);
        record_put32(row + n - 4, event_sum(row, n));
        assert(row_insert(&store, offset, row, n));
        assert(row_load(&store, offset + (sqlite3_int64)n - 1));
        assert(store.row_at == offset && store.row_bytes == n && !memcmp(store.row_cache, row, n));
        offset += (sqlite3_int64)n;
    }
    assert(scalar(db, "SELECT count(*) FROM article_records WHERE stream=3 AND recipient_id=137 "
                      "AND created_at=4294967297 AND length(login)=32 AND title='title' "
                      "AND hex(body)='6162630D0A' AND record_id=parent_id+1") == 2);
    free(store.row_cache);
    assert(sql(db, "ROLLBACK TO article;RELEASE article"));
}

static void draft_projection(sqlite3 *db) {
    Store store = {.db = db, .id = 3, .kind = 3};
    assert(sql(db, "SAVEPOINT draft;INSERT INTO streams VALUES(3);"
                   "INSERT INTO record_streams VALUES(3,3,CAST('RTMEMB01' AS BLOB))"));
    const size_t sizes[] = {1152, 128, 129};
    sqlite3_int64 offset = 8;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned char row[1152] = {0};
        const size_t n = sizes[i];
        row[0] = i ? 'd' : 'D';
        row[1] = 1;
        record_put32(row + 4, 23);
        record_put32(row + 8, 137);
        record_put32(row + 12, 2);
        record_put32(row + 16, i + 1);
        record_put32(row + 20, 5);
        record_put32(row + 24, i + 11);
        memcpy(row + 32, "draft", 5);
        memset(row + 112, 'X', i + 9);
        memcpy(row + 121 + i, "\r\n", 2);
        record_put32(row + n - 4, event_sum(row, n));
        assert(row_insert(&store, offset, row, n));
        assert(row_load(&store, offset));
        assert(store.row_bytes == n && !memcmp(store.row_cache, row, n));
        offset += (sqlite3_int64)n;
    }
    assert(scalar(db, "SELECT count(*) FROM member_records WHERE stream=3 AND record_id=23 "
                      "AND title='draft' AND length(body) BETWEEN 11 AND 13") == 3);
    free(store.row_cache);
    assert(sql(db, "ROLLBACK TO draft;RELEASE draft"));
}

static size_t encode_mail_fixture(unsigned char *r, unsigned count) {
    size_t n = 128 + 5 + 4 * count;
    if (count > 1) {
        r[0] = 'u';
    } else {
        r[0] = count ? 't' : 's';
    }
    r[2] = count > 1 ? (unsigned char)count : 0;
    record_put32(r + 8, 100 + count);
    record_put32(r + 12, 1);
    record_put32(r + 16, 2);
    record_put32(r + 20, 1);
    record_put32(r + 24, 7);
    record_put32(r + 28, 5);
    record_put32(r + 32, 5);
    record_put32(r + 36, 1720000000);
    memcpy(r + 44, "title", 5);
    memcpy(r + 124, "hello", 5);
    for (unsigned i = 0; i < count; i++) {
        record_put32(r + 129 + 4 * i, 200 + i);
    }
    record_put32(r + n - 4, event_sum(r, n));
    assert(row_size(2, r) == n);
    return n;
}

static sqlite3_int64 mail_attachment_roundtrip(Store *store, int version) {
    sqlite3 *db = store->db;
    unsigned char expected[BLOCK] = "LNMAIL01";
    sqlite3_int64 at = 8;
    for (unsigned count = 0; count <= 16; count++) {
        unsigned char r[256] = {0};
        size_t n = encode_mail_fixture(r, count);
        assert((size_t)at + n <= sizeof(expected));
        memcpy(expected + at, r, n);
        if (version >= 4 && count == 16) {
            wide_attachment_key(db, r, n);
            interrupted_attachments(store, at, r, n);
        }
        if (version >= 4 && count == 0) {
            /* Even an empty list needs a usable relation. */
            assert(sql(db, "BEGIN IMMEDIATE;DROP TABLE mail_attachments"));
            assert(!row_insert(store, at, r, n));
            assert(!sqlite3_next_stmt(db, NULL));
            assert(sql(db, "ROLLBACK"));
        }
        assert(sql(db, "BEGIN IMMEDIATE"));
        assert(row_insert(store, at, r, n));
        assert(sql(db, "COMMIT"));
        store->row_bytes = 0;
        assert(row_load(store, at));
        assert(store->row_bytes == n && !memcmp(store->row_cache, r, n));
        at += (sqlite3_int64)n;
    }
    store->length = at;
    unsigned char block[BLOCK];
    assert(row_block(store, 0, block));
    assert(!memcmp(block, "LNMAIL01", 8));
    assert(!memcmp(block, expected, BLOCK));
    if (version >= 4) {
        mail_block_recovery(store, expected);
    }
    return at;
}

/* Export the intact fixture before intentionally corrupting any attachment rows. */
static void export_schema_fixture(sqlite3 *db, int version) {
    char path[4096];
    assert(snprintf(path, sizeof(path), "%s%d.sqlite", output_prefix, version) <
           (int)sizeof(path));
    assert(sql(db, "CREATE TABLE storage_meta(id INTEGER PRIMARY KEY,version INTEGER);"));
    char query[100];
    snprintf(query, sizeof(query), "INSERT INTO storage_meta VALUES(1,%d)", version);
    assert(sql(db, query));
    sqlite3 *target = NULL;
    assert(sqlite3_open(path, &target) == SQLITE_OK);
    sqlite3_backup *copy = sqlite3_backup_init(target, "main", db, "main");
    assert(copy);
    assert(sqlite3_backup_step(copy, -1) == SQLITE_DONE);
    assert(sqlite3_backup_finish(copy) == SQLITE_OK);
    sqlite3_close(target);
}

static void reject_truncated_attributes(Store *store) {
    sqlite3 *db = store->db;
    assert(sql(
        db,
        "BEGIN;UPDATE mail_records SET attributes=substr(attributes,1,48) WHERE offset=141"));
    store->row_bytes = 0;
    assert(row_load(store, 8));
    assert(!row_load(store, 141) && !store->row_bytes);
    assert(row_load(store, 8) && record_get32(store->row_cache + 8) == 100);
    assert(sql(db, "ROLLBACK"));
}

static void check_attachment_integrity(Store *store, int version, sqlite3_int64 end) {
    sqlite3 *db = store->db;
    assert(scalar(db, "SELECT count(*) FROM mail_attachments") == 136);
    assert(scalar(db, version >= 5
                          ? "SELECT count(*) FROM mail_records WHERE length(attributes)!=0"
                          : "SELECT count(*) FROM mail_records WHERE length(attributes)!=48") ==
           0);
    assert(!sql(db, "INSERT INTO mail_attachments VALUES(1,999999,0,1)"));
    assert(!sql(db, "INSERT INTO mail_attachments VALUES(1,8,16,1)"));
    assert(!sql(db, "INSERT INTO mail_attachments VALUES(1,8,0,0)"));
    /* A valid file with a gap in its ordinal cannot fill the next slot. */
    assert(sql(db, "SAVEPOINT bad_order"));
    assert(sql(db, "UPDATE mail_attachments SET ordinal=3 WHERE offset=141"));
    assert(sqlite3_changes(db) == 1);
    store->row_bytes = 0;
    assert(!row_load(store, 141) && !store->row_bytes);
    assert(!sqlite3_next_stmt(db, NULL));
    assert(sql(db, "ROLLBACK TO bad_order;RELEASE bad_order"));
    assert(row_load(store, 141) && record_get32(store->row_cache + 129) == 200);
    /* An interrupted transaction must not leave a parent or attachment. */
    unsigned char r[132] = {0};
    r[0] = 't';
    record_put32(r + 8, 999);
    record_put32(r + 124, 5);
    assert(sql(
        db,
        "CREATE TRIGGER disk_full BEFORE INSERT ON mail_attachments BEGIN SELECT RAISE(ABORT,'disk full fixture'); END;BEGIN IMMEDIATE"));
    assert(!row_insert(store, end, r, sizeof(r)));
    assert(sql(db, "ROLLBACK;DROP TRIGGER disk_full"));
    assert(scalar(db, "SELECT count(*) FROM mail_records WHERE record_id=999") == 0);
    /* Missing/extra relationships must fail closed, even with valid SQL. */
    assert(sql(db, "INSERT INTO mail_attachments VALUES(1,8,0,1)"));
    store->row_bytes = 0;
    assert(!row_load(store, 8));
    assert(sql(
        db,
        "DELETE FROM mail_attachments WHERE offset=8;DELETE FROM mail_attachments WHERE offset=141"));
    store->row_bytes = 0;
    assert(!row_load(store, 141));
    assert(sql(db, "DELETE FROM streams WHERE id=1"));
    assert(scalar(db, "SELECT count(*) FROM mail_attachments") == 0);
}

static void exercise(int version) {
    sqlite3 *db = NULL;
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    storage_version = version;
    structured_requested = 1;
    assert(sql(
        db,
        "PRAGMA foreign_keys=ON;CREATE TABLE streams(id INTEGER PRIMARY KEY);INSERT INTO streams VALUES(1);"));
    assert(row_schema(db));
    stream_kind_range(db, version);
    stream_indexes(db, version);
    article_projection(db);
    draft_projection(db);
    if (version >= 3) {
        event_layouts(db);
        event_blocks(db);
    }
    assert(sql(db, "INSERT INTO record_streams VALUES(1,2,x'4c4e4d41494c3031');"));
    Store store = {.db = db, .id = 1, .kind = 2};
    stream_lookup(db);
    assert(row_kind(&store) == 2);
    mail_projection(&store);
    mail_text_retry(&store);
    sqlite3_int64 end = mail_attachment_roundtrip(&store, version);
    assert(!strcmp(record_kinds[4].magic, "LNPROF01"));
    assert(stream_kind((const unsigned char *)"LNPROF01", 3) == 4);
    if (output_prefix) {
        export_schema_fixture(db, version);
    }
    if (version < 4) {
        reject_truncated_attributes(&store);
    } else {
        check_attachment_integrity(&store, version, end);
    }
    free(store.row_cache);
    sqlite3_close(db);
}
int main(int argc, char **argv) {
    if (argc == 2) {
        output_prefix = argv[1];
    }
    record_boundaries();
    article_and_draft_frames();
    puts("PASS: article and draft frame boundaries in the SQLite codec");
    mail_record_boundaries();
    final_partial_block();
    exercise(2);
    exercise(3);
    exercise(4);
    exercise(5);
    puts("PASS: schema 2..5 article trailers and draft padding in columns and replay");
    puts("PASS: mail header fields, attachment order and inline tails across schemas 2..5");
    puts("PASS: fixed and compact mail frame limits and attachment counts");
    puts("PASS: mail block recovery after extra, gapped and missing attachments");
    puts("PASS: stream index columns and schema reopen");
    puts("PASS: event padding before and after content metadata with valid checksums");
    puts("PASS: schema kind limits and all 13 event tables");
    puts("PASS: mail and event text limit rejection and retry at the same offset");
    puts("PASS: event block recovery after mid-block corruption and split record read");
    puts(
        "PASS schema 2/3/4/5 mail codec: 0..16 attachments, byte-exact roundtrip, constraints, rollback, corruption, cascade");
    return 0;
}
