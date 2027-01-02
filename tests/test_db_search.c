#define _POSIX_C_SOURCE 200809L
#include "db_index.h"
#include <assert.h>

/* The standalone index test has no storage backend. Use real file I/O for
 * ordinary descriptors and a controlled revision for a stored source. */
static int stored_fd = -1;
static int revision;

int storage_signature(int fd, unsigned char digest[32]) {
    if (fd != stored_fd) {
        return 0;
    }
    if (revision < 0) {
        return -1;
    }
    memset(digest, revision, 32);
    return 1;
}

#ifdef _WIN32
#define TEST_FILENO _fileno
#define TEST_SEEK _lseeki64
#else
#define TEST_FILENO fileno
#define TEST_SEEK lseek
off_t storage_seek(int fd, off_t offset, int origin) {
    return lseek(fd, offset, origin);
}

ssize_t storage_read(int fd, void *buffer, size_t size) {
    return read(fd, buffer, size);
}
#endif

static void check_source_signatures(void) {
    FILE *a = tmpfile();
    FILE *b = tmpfile();
    assert(a && b);
    static const unsigned char block[65536] = {1};
    assert(fwrite(block, 1, sizeof(block), a) == sizeof(block));
    assert(fputs("tail", a) >= 0 && !fflush(a));
    int fds[] = {TEST_FILENO(a), TEST_FILENO(b)};
    assert(fds[0] >= 0 && fds[1] >= 0);
    assert(TEST_SEEK(fds[0], 45, SEEK_SET) == 45);
    DbCheckpointSignature before = db_checkpoint_signature(fds, 2);
    assert(before.valid && TEST_SEEK(fds[0], 0, SEEK_CUR) == 45);
    assert(TEST_SEEK(fds[1], 0, SEEK_CUR) == 0);

    char text[6];
    assert(db_read_text(fds[0], sizeof(block), 4, text, sizeof(text)));
    assert(!strcmp(text, "tail"));
    assert(!db_read_text(fds[0], sizeof(block), 5, text, sizeof(text)));
    assert(!memcmp(text, "\0\0\0\0", 4));
    DbCheckpointSignature again = db_checkpoint_signature(fds, 2);
    assert(again.valid && !memcmp(before.digest, again.digest, sizeof(before.digest)));
    assert(TEST_SEEK(fds[0], 0, SEEK_CUR) == (int64_t)sizeof(block) + 4);
    assert(!fseek(a, (long)sizeof(block), SEEK_SET));
    assert(fputs("TAIL", a) >= 0 && !fflush(a));
    again = db_checkpoint_signature(fds, 2);
    assert(again.valid && memcmp(before.digest, again.digest, sizeof(before.digest)));
    before = again;
    int reversed[] = {fds[1], fds[0]};
    again = db_checkpoint_signature(reversed, 2);
    assert(again.valid && memcmp(before.digest, again.digest, sizeof(before.digest)));

    stored_fd = fds[1];
    revision = 1;
    before = db_checkpoint_signature(fds, 2);
    assert(before.valid);
    revision = 2;
    again = db_checkpoint_signature(fds, 2);
    assert(again.valid && memcmp(before.digest, again.digest, sizeof(before.digest)));
    revision = -1;
    assert(!db_checkpoint_signature(fds, 2).valid);
    assert(TEST_SEEK(fds[0], 0, SEEK_CUR) == (int64_t)sizeof(block) + 4);
    stored_fd = -1;
    assert(!fclose(b));
    assert(!fclose(a));
    puts("PASS: checkpoint file positions, short body, source order and revision errors");
}

static void check_search_phrases(void) {
    DbIndex index = {0};
    db_open(&index, NULL, "", sizeof(uint32_t));
    db_search_open(&index);

    /* A short query leaves the caller at its starting candidate, even a gap. */
    assert(db_search_next(&index, 7, "", 0) == 7);
    assert(db_search_next(&index, 7, "*", 1) == 7);
    assert(db_search_next(&index, 7, "記事", 0) == 7);
    assert(!index.search[DB_SEARCH_ASCENDING] && !index.search[DB_SEARCH_DESCENDING]);

    char quotes[81];
    memset(quotes, '"', 80);
    quotes[80] = 0;
    db_search_set(&index, 21, "red", quotes, 79);
    db_search_set(&index, 22, "投稿者", quotes, 80);
    db_search_set(&index, 23, "red OR blue", "", 0);
    db_search_set(&index, 24, "blue", "", 0);
    assert(db_search_next(&index, 7, quotes, 0) == 22);
    assert(db_search_next(&index, 21, quotes, 1) == 0);
    assert(db_search_next(&index, 24, "投稿者", 1) == 22);
    assert(db_search_next(&index, 7, "red OR blue", 0) == 23);
    assert(db_search_next(&index, 24, "red OR blue", 1) == 23);
    assert(!sqlite3_stmt_busy(index.search[DB_SEARCH_ASCENDING]));
    assert(!sqlite3_stmt_busy(index.search[DB_SEARCH_DESCENDING]));
    db_close(&index);
    puts("PASS: trigram threshold, literal operators and 80 quoted bytes in both directions");
}

static void check_changes(DbIndex *index) {
    char title[] = "quoted \"title\"";
    char body[] = "sample tail";
    db_search_set(index, 1, title, body, 6);
    memset(title, 'X', sizeof(title) - 1);
    memset(body, 'Y', sizeof(body) - 1);
    assert(db_search_next(index, 1, "\"title\"", 0) == 1);
    assert(db_search_next(index, 1, "sample", 0) == 1);
    assert(db_search_next(index, 1, "tail", 0) == 0);

    db_search_set(index, 2, "別の記事", "sample", 6);
    assert(db_search_next(index, 2, "sample", 0) == 2);
    assert(db_search_next(index, 1, "sample", 1) == 1);
    assert(db_search_next(index, 2, "sample", 1) == 2);
    assert(db_search_next(index, 7, "記事", 0) == 7);
    assert(db_search_next(index, 1, "別の記事", 0) == 2);
    assert(db_search_next(index, 1, "Sample", 0) == 0);

    db_search_title(index, 1, "replacement");
    assert(db_search_next(index, 1, "quoted", 0) == 0);
    assert(db_search_next(index, 2, "replacement", 1) == 1);
    db_search_title(index, 2, "replacement");
    assert(db_search_next(index, 2, "replacement", 1) == 2);
    assert(db_search_next(index, 1, "replacement", 0) == 1);
    assert(db_search_next(index, 1, "別の記事", 0) == 0);
}

static void check_partial_cache(void) {
    DbIndex index = {0};
    db_open(&index, NULL, "", sizeof(uint64_t));
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < DB_CELLS; i++) {
            uint64_t *value = db_at(&index, i);
            assert(index.recent == DB_CELLS - 1 - i && !*value);
            *value = i + 1;
            assert(*(uint64_t *)db_at(&index, i / 2) == i / 2 + 1);
            assert(db_at(&index, i) == value);
        }

        /* The lower slot wins an age tie, even when slot zero is the most recent. */
        for (unsigned i = 0; i < DB_CELLS; i++) {
            index.cells[i].age = 1;
        }
        assert(!*(uint64_t *)db_at(&index, DB_CELLS) && index.recent == 0);
        assert(*(uint64_t *)db_at(&index, DB_CELLS - 1) == DB_CELLS);
        assert(index.recent == 1);
        db_reset(&index);
    }
    db_close(&index);
    puts("PASS: partial cache hits, reset, allocation order and oldest slot ties");
}

static void check_cells(void) {
    DbIndex index = {0};
    DbIndex other = {0};
    const uint64_t high = (UINT64_C(1) << 32) | 1;
    db_open(&index, NULL, "", sizeof(uint64_t));
    db_open(&other, NULL, "", sizeof(uint64_t));
    uint64_t *first = db_at(&index, 0);
    *first = 1;
    uint64_t *second = db_at(&index, 1);
    assert(*second == 0);
    *second = 2;
    for (unsigned i = 2; i < DB_CELLS; i++) {
        uint64_t *value = db_at(&index, i);
        assert(*value == 0);
        *value = i + 1;
    }

    /* Refresh 0 so that 1, not 0, is written back on the next miss. */
    assert(db_at(&index, 0) == first);
    uint64_t *extra = db_at(&index, high);
    assert(extra == second && *extra == 0);
    *extra = UINT64_MAX;
    assert(db_at(&index, high) == extra);
    assert(db_at(&index, 0) == first && *first == 1);
    assert(*(uint64_t *)db_at(&index, 1) == 2);
    assert(*(uint64_t *)db_at(&index, high) == UINT64_MAX);
    assert(*(uint64_t *)db_at(&other, high) == 0);
    *(uint64_t *)db_at(&other, high) = 42;

    for (unsigned i = 0; i < DB_CELLS; i++) {
        assert(*(uint64_t *)db_at(&index, i) == i + 1);
    }
    assert(*(uint64_t *)db_at(&index, high) == UINT64_MAX);
    db_flush(&index);
    db_reset(&index);
    assert(*(uint64_t *)db_at(&index, high) == 0);
    assert(*(uint64_t *)db_at(&index, 1) == 0);
    db_close(&index);
    assert(*(uint64_t *)db_at(&other, high) == 42);
    db_close(&other);
    puts("PASS: working index eviction, full-width keys, write-back, reset and isolation");
}

static void check_checkpoint(void) {
    DbIndex index = {0};
    DbCheckpointSignature signature = {.digest = {7}, .valid = 1};
    const DbCheckpointSignature invalid = {0};
    const uint32_t meta[] = {1, 0, UINT32_MAX};
    uint32_t restored[3] = {0};
    db_open(&index, NULL, "", sizeof(uint64_t));
    assert(!db_checkpoint_load(&index, &signature, restored, sizeof(restored)));
    db_checkpoint_store(&index, &signature, meta, sizeof(meta));
    assert(db_checkpoint_load(&index, &signature, restored, sizeof(restored)));
    assert(memcmp(restored, meta, sizeof(meta)) == 0);

    memset(restored, 0, sizeof(restored));
    assert(!db_checkpoint_load(&index, &invalid, restored, sizeof(restored)));
    assert(!db_checkpoint_load(&index, &signature, restored, sizeof(restored) - 1));
    signature.digest[31] = 1;
    assert(!db_checkpoint_load(&index, &signature, restored, sizeof(restored)));
    signature.digest[31] = 0;
    db_exec(&index, "UPDATE checkpoint SET cellsize=cellsize+1");
    assert(!db_checkpoint_load(&index, &signature, restored, sizeof(restored)));
    db_checkpoint_store(&index, &signature, meta, sizeof(meta));
    db_exec(&index, "UPDATE checkpoint SET format=format+1");
    assert(!db_checkpoint_load(&index, &signature, restored, sizeof(restored)));
    db_checkpoint_store(&index, &signature, meta, sizeof(meta));
    db_checkpoint_store(&index, &invalid, meta, sizeof(meta));
    assert(!db_checkpoint_load(&index, &signature, restored, sizeof(restored)));
    assert(restored[0] == 0 && restored[1] == 0 && restored[2] == 0);
    db_close(&index);
    puts("PASS: checkpoint signature, metadata length, cell size, format and invalidation");
}

static void check_checkpoint_group(void) {
    DbIndex messages = {0};
    DbIndex drafts = {0};
    DbIndex attachments = {0};
    DbIndex *const indexes[] = {&messages, &drafts, &attachments};
    const DbCheckpointSignature signature = {.digest = {9}, .valid = 1};
    const DbCheckpointSignature invalid = {0};
    const uint32_t meta[] = {4, 0, UINT32_MAX};
    const uint32_t stale[] = {4, 0, 0};
    uint32_t restored[3] = {0};
    db_open(&messages, NULL, "", 256);
    db_open(&drafts, NULL, "", 256);
    db_open(&attachments, NULL, "", 8);
    db_checkpoint_store_group(indexes, 3, &signature, meta, sizeof(meta));
    assert(db_checkpoint_load_group(indexes, 3, &signature, restored, sizeof(restored)));
    assert(memcmp(restored, meta, sizeof(meta)) == 0);

    for (size_t i = 0; i < 3; i++) {
        db_checkpoint_store(indexes[i], &signature, stale, sizeof(stale));
        assert(!db_checkpoint_load_group(indexes, 3, &signature, restored, sizeof(restored)));
        db_checkpoint_store(indexes[i], &signature, meta, sizeof(meta));
        assert(db_checkpoint_load_group(indexes, 3, &signature, restored, sizeof(restored)));
    }
    db_reset(&attachments);
    assert(!db_checkpoint_load_group(indexes, 3, &signature, restored, sizeof(restored)));
    assert(db_checkpoint_load_group(indexes, 2, &signature, restored, sizeof(restored)));
    db_checkpoint_store_group(indexes, 2, &invalid, meta, sizeof(meta));
    assert(!db_checkpoint_load(&messages, &signature, restored, sizeof(restored)));
    assert(!db_checkpoint_load(&drafts, &signature, restored, sizeof(restored)));
    db_close(&attachments);
    db_close(&drafts);
    db_close(&messages);
    puts("PASS: checkpoint group restores only matching indexes with individual cell sizes");
}

typedef struct {
    unsigned commits, rollbacks, writes;
} IndexEvents;

static int count_commit(void *context) {
    IndexEvents *events = context;
    events->commits++;
    return 0;
}

static void count_rollback(void *context) {
    IndexEvents *events = context;
    events->rollbacks++;
}

static void count_write(void *context, int op, const char *db, const char *table,
                        sqlite3_int64 id) {
    (void)op;
    (void)db;
    (void)id;
    IndexEvents *events = context;
    if (!strcmp(table, "cells")) {
        events->writes++;
    }
}

/* A failed startup can own prepared searches, evicted data and dirty
 * cells. Only orderly shutdown may publish any of these changes. */
static void check_index_shutdown(void) {
    DbIndex index = {0};
    db_discard(&index);
    for (int commit = 0; commit <= 1; commit++) {
        IndexEvents events = {0};
        db_open(&index, NULL, "", sizeof(uint32_t));
        db_search_open(&index);
        db_search_set(&index, 1, "working", "index", 5);
        assert(db_search_next(&index, 1, "working", 0) == 1);
        for (unsigned i = 0; i <= DB_CELLS; i++) {
            *(uint32_t *)db_at(&index, i) = i + 1;
        }
        sqlite3_commit_hook(index.sql, count_commit, &events);
        sqlite3_rollback_hook(index.sql, count_rollback, &events);
        sqlite3_update_hook(index.sql, count_write, &events);
        if (commit) {
            db_close(&index);
            assert(events.commits == 1 && !events.rollbacks && events.writes == DB_CELLS);
        } else {
            db_discard(&index);
            assert(!events.commits && events.rollbacks == 1 && !events.writes);
        }
        assert(!index.sql && !index.get && !index.put && !index.cells[0].data);
        db_discard(&index);
    }
    puts("PASS: failed startup rolls back without flushing working cells");
}

int main(void) {
    check_index_shutdown();
    check_source_signatures();
    check_checkpoint_group();
    check_checkpoint();
    check_partial_cache();
    check_cells();
    check_search_phrases();
    DbIndex articles = {0};
    DbIndex mail = {0};
    db_open(&mail, NULL, "", sizeof(uint32_t));
    db_search_open(&mail);
    db_search_set(&mail, 1, "private", "inbox", 5);
    for (unsigned pass = 0; pass < 2; pass++) {
        db_open(&articles, NULL, "", sizeof(uint32_t));
        db_search_open(&articles);
        check_changes(&articles);
        assert(db_search_next(&articles, 1, "private", 0) == 0);
        assert(db_search_next(&mail, 1, "private", 0) == 1);
        assert(db_search_next(&mail, 1, "sample", 0) == 0);

        db_search_open(&articles);
        assert(db_search_next(&articles, 1, "replacement", 0) == 0);
        check_changes(&articles);
        db_close(&articles);
        assert(db_search_next(&mail, 1, "inbox", 0) == 1);
    }
    db_close(&mail);
    puts("PASS: separate article and mail indexes, retitle, both directions, rebuild and reopen");
    return 0;
}
