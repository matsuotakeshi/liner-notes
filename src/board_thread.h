#ifndef LINER_BOARD_THREAD_H
#define LINER_BOARD_THREAD_H

/** @file
 * @brief Derived thread links and visibility owned by the single board worker.
 */
#include "board_record.h"

/* Keep the cached article cell layout unchanged. Only the fields from root through latest
 * are rebuilt when an existing branch is detached. */
typedef struct {
    uint32_t parent, root, depth, child, last_child, next, prev, replies, latest;
    uint64_t created;
    uint32_t board, origin;
    char author[BOARD_RECORD_AUTHOR + 1];
    char title[BOARD_RECORD_TITLE + 1];
    uint64_t body_offset;
    uint32_t body_size;
} Article;

typedef struct {
    uint32_t articles, moderation, extras;
    size_t moves;
} BoardThreadGeneration;

typedef struct {
    /* One-based IDs. An append borrows at most four cells together.
     * Longer walks keep only IDs across lookups. */
    Article *(*lookup)(uint32_t id);
    unsigned char *visibility;
    size_t capacity;
    BoardThreadGeneration cached;
} BoardThreadIndex;

/** Attach a new article after its parent and earlier siblings have been indexed. */
void board_thread_append(BoardThreadIndex *index, uint32_t id);

/** Rebuild derived links through the last article present at the time of a move. */
void board_thread_rebuild(BoardThreadIndex *index, uint32_t through);

/** Test membership in the branch rooted at root, including root itself. */
int board_thread_contains(const BoardThreadIndex *index, uint32_t id, uint32_t root);

/** Return the next depth-first ID, or zero at the end. No visibility filtering. */
uint32_t board_thread_next(const BoardThreadIndex *index, uint32_t id);

/** Return 1 for hidden/removed ancestry or an invalid ID, 0 otherwise, -1 on
 * allocation failure. Board and member access checks remain separate. */
int board_thread_unavailable(BoardThreadIndex *index, uint32_t id, uint32_t count, size_t moves);

/** Release cached visibility after the worker stops. Retain the borrowed lookup function. */
void board_thread_clear(BoardThreadIndex *index);

#endif
