#define _POSIX_C_SOURCE 200809L
#include "db_index.h"
#include <assert.h>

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

int main(void) {
    check_checkpoint_group();
    check_checkpoint();
    check_cells();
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
