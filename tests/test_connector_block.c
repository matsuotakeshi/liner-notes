/* Inspect released bytes before handing storage back to the allocator.
 * Only the connector implementation sees these allocation hooks. */
#include "connector_core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_next;
static unsigned attempts, releases;
static unsigned char *allocation;
static size_t expected_wipe;

static void *block_allocate(size_t size) {
    assert(!allocation);
    attempts++;
    if (fail_next) {
        fail_next = 0;
        return NULL;
    }
    allocation = malloc(size);
    assert(allocation);
    memset(allocation, 0x59, size);
    return allocation;
}

static void block_release(void *data) {
    if (!data) {
        return;
    }
    assert(data == allocation);
    for (size_t i = 0; i < expected_wipe; i++) {
        assert(allocation[i] == 0);
    }
    expected_wipe = 0;
    releases++;
    free(allocation);
    allocation = NULL;
}

#define malloc block_allocate
#define free block_release
#include "../src/connector_core.c"
#undef free
#undef malloc

static void assert_idle(const ConnectorBlock *block) {
    assert(!block->data && !block->size && !block->used && !block->deadline);
    assert(!allocation && !expected_wipe && !fail_next);
    assert(!connector_block_expired(block, UINT64_MAX));
}

/* Clearing a partial update, even when replacing it with an invalid request,
 * must cover received bytes beyond the first NUL. */
static void partial_update(ConnectorBlock *block) {
    assert(connector_block_begin(block, CONNECTOR_UPDATE_BLOCK, 6, 100) == 1);
    assert(connector_block_append(block, "a\0b", 3) == 0);
    expected_wipe = 3;
}

static void discarded_updates(void) {
    ConnectorBlock block = {0};
    partial_update(&block);
    assert(connector_block_expired(&block, 60100));
    connector_block_clear(&block);
    connector_block_clear(&block);
    assert_idle(&block);
    assert(attempts == 1 && releases == 1);

    partial_update(&block);
    assert(!connector_block_begin(&block, CONNECTOR_FILE_BLOCK, SIZE_MAX, 100));
    assert_idle(&block);
    assert(attempts == 2 && releases == 2);

    partial_update(&block);
    assert(connector_block_append(&block, "more", 4) == -1);
    assert_idle(&block);
    assert(attempts == 3 && releases == 3);
}

static void failed_replacement(ConnectorBlockKind kind) {
    ConnectorBlock block = {0};
    unsigned before = attempts, freed = releases;
    partial_update(&block);
    fail_next = 1;
    assert(connector_block_begin(&block, kind, 2, 200) == -1);
    assert_idle(&block);
    assert(attempts == before + 2 && releases == freed + 1);

    assert(connector_block_begin(&block, kind, 2, 300) == 1);
    assert(block.kind == kind && block.deadline == 60300);
    assert(connector_block_append(&block, "ok", 2) == 1);
    expected_wipe = kind == CONNECTOR_UPDATE_BLOCK ? 2 : 0;
    connector_block_clear(&block);
    assert_idle(&block);
    assert(attempts == before + 3 && releases == freed + 2);
}

int main(void) {
    discarded_updates();
    failed_replacement(CONNECTOR_FILE_BLOCK);
    failed_replacement(CONNECTOR_LINK_BLOCK);
    failed_replacement(CONNECTOR_UPDATE_BLOCK);
    puts("PASS: connector block replacement failure, update clearing and reuse");
    return 0;
}
