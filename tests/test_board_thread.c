#include "board_thread.h"
#include "extras.h"
#include "moderation.h"
#include "store_limits.h"
#include <assert.h>
#include <stdio.h>

enum { CHAIN_LENGTH = 10000 };
static Article articles[CHAIN_LENGTH];
static uint32_t hidden, removed, moderation_revision, extras_revision, checks;

static Article *lookup(uint32_t id) {
    assert(id && id <= CHAIN_LENGTH);
    return &articles[id - 1];
}

uint32_t moderation_count(void) {
    return moderation_revision;
}

uint32_t extras_audit_count(void) {
    return extras_revision;
}

int moderation_hidden(uint32_t id) {
    checks++;
    return id == hidden;
}

int extras_removed(uint32_t id) {
    return id == removed;
}

static void check_deep_chain(BoardThreadIndex *index) {
    for (uint32_t id = 1; id <= CHAIN_LENGTH; id++) {
        lookup(id)->parent = id - 1;
        board_thread_append(index, id);
    }
    assert(lookup(1)->replies == CHAIN_LENGTH - 1);
    assert(lookup(CHAIN_LENGTH)->depth == CHAIN_LENGTH - 1);
    assert(board_thread_next(index, CHAIN_LENGTH) == 0);
    assert(board_thread_unavailable(index, CHAIN_LENGTH, CHAIN_LENGTH, 0) == 0);
    assert(checks == CHAIN_LENGTH);
    for (uint32_t id = 1; id <= CHAIN_LENGTH; id++) {
        assert(board_thread_unavailable(index, id, CHAIN_LENGTH, 0) == 0);
    }
    assert(checks == CHAIN_LENGTH);

    hidden = 2;
    moderation_revision++;
    assert(board_thread_unavailable(index, CHAIN_LENGTH, CHAIN_LENGTH, 0) == 1);
    assert(board_thread_unavailable(index, 1, CHAIN_LENGTH, 0) == 0);
    removed = 3;
    extras_revision++;
    assert(board_thread_unavailable(index, 3, CHAIN_LENGTH, 0) == 1);
    hidden = 0;
    moderation_revision++;
    assert(board_thread_unavailable(index, 2, CHAIN_LENGTH, 0) == 0);
    assert(board_thread_unavailable(index, CHAIN_LENGTH, CHAIN_LENGTH, 0) == 1);
    removed = 0;
    extras_revision++;
    assert(board_thread_unavailable(index, CHAIN_LENGTH, CHAIN_LENGTH, 0) == 0);
}

static void check_branches(BoardThreadIndex *index) {
    lookup(1)->parent = 0;
    lookup(2)->parent = 1;
    lookup(3)->parent = 1;
    lookup(4)->parent = 2;
    board_thread_rebuild(index, 4);
    assert(board_thread_next(index, 1) == 2);
    assert(board_thread_next(index, 2) == 4);
    assert(board_thread_next(index, 4) == 3);
    assert(board_thread_next(index, 3) == 0);
    assert(lookup(3)->prev == 2 && lookup(2)->next == 3);
    assert(board_thread_contains(index, 4, 2));
    assert(!board_thread_contains(index, 3, 2));
    hidden = 1;
    moderation_revision++;
    assert(board_thread_unavailable(index, 4, 4, 0) == 1);
    lookup(2)->parent = 0;
    board_thread_rebuild(index, 4);
    assert(board_thread_unavailable(index, 4, 4, 1) == 0);
    assert(board_thread_unavailable(index, 3, 4, 1) == 1);
    assert(lookup(2)->prev == 0 && lookup(2)->next == 0 && lookup(3)->prev == 0);
    assert(lookup(1)->replies == 1 && lookup(1)->latest == 3);
    assert(lookup(2)->replies == 1 && lookup(2)->latest == 4);
    assert(lookup(4)->root == 2 && lookup(4)->depth == 1);
}

static void check_invalid_ancestry(BoardThreadIndex *index) {
    /* An invalid parent must not be dereferenced, and a cycle must terminate. */
    lookup(4)->parent = 2;
    lookup(2)->parent = 5;
    assert(board_thread_unavailable(index, 4, 4, 2) == 1);
    lookup(2)->parent = 4;
    assert(board_thread_unavailable(index, 4, 4, 3) == 1);
    assert(board_thread_unavailable(index, 2, 4, 3) == 1);
    assert(board_thread_unavailable(index, 0, 4, 3) == 1);
    assert(board_thread_unavailable(index, 5, 4, 3) == 1);
}

static void check_sparse_growth(void) {
    void *storage = NULL;
    size_t capacity = 0;
    assert(store_reserve(&storage, &capacity, 0, 1));
    assert(!storage && !capacity);
    assert(store_reserve(&storage, &capacity, 63, 1));
    assert(storage && capacity == 64);
    unsigned char *flags = storage;
    for (size_t i = 0; i < capacity; i++) {
        assert(flags[i] == 0);
        flags[i] = (unsigned char)(i + 1);
    }
    assert(store_reserve(&storage, &capacity, 64, 1));
    assert(storage == flags && capacity == 64);
    assert(store_reserve(&storage, &capacity, 65, 1));
    assert(storage && capacity == 128);
    flags = storage;
    for (size_t i = 0; i < capacity; i++) {
        assert(flags[i] == (i < 64 ? i + 1 : 0));
    }
    free(storage);

    /* Reject an impossible byte count without changing slot width mid-array. */
    storage = NULL;
    capacity = 0;
    assert(store_reserve(&storage, &capacity, 1, sizeof(uint32_t)));
    uint32_t *totals = storage;
    totals[0] = UINT32_MAX;
    assert(!store_reserve(&storage, &capacity, SIZE_MAX, sizeof(*totals)));
    assert(storage == totals && capacity == 64 && totals[0] == UINT32_MAX);
    free(storage);
}

static void check_visibility_growth(BoardThreadIndex *index) {
    lookup(63)->parent = 0;
    hidden = 63;
    moderation_revision++;
    assert(board_thread_unavailable(index, 63, 63, 0) == 1);
    assert(index->capacity == 64);
    lookup(64)->parent = 63;
    assert(board_thread_unavailable(index, 64, 64, 0) == 1);
    assert(index->capacity == 128);
    hidden = 0;
    moderation_revision++;
    assert(board_thread_unavailable(index, 64, 64, 0) == 0);
    board_thread_clear(index);
}

int main(void) {
    BoardThreadIndex index = {.lookup = lookup};
    check_sparse_growth();
    check_deep_chain(&index);
    check_branches(&index);
    check_invalid_ancestry(&index);
    board_thread_clear(&index);
    assert(!index.visibility && !index.capacity);
    lookup(2)->parent = 0;
    assert(board_thread_unavailable(&index, 4, 4, 3) == 0);
    board_thread_clear(&index);
    check_visibility_growth(&index);
    puts("PASS: thread links, deep visibility cache, move invalidation and invalid ancestry");
    return 0;
}
