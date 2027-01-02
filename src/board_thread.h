#ifndef LINER_BOARD_THREAD_H
#define LINER_BOARD_THREAD_H

/** @file
 * @brief Derived thread links and visibility owned by the single board worker.
 */
#include "board_record.h"

/** @brief Cached article metadata. Keep the cell layout unchanged.
 * Only fields from root through latest are rebuilt after a branch detaches.
 */
typedef struct {
    uint32_t parent,                      /**< Immediate parent, or zero for a thread root. */
        root,                             /**< Root of this thread. */
        depth,                            /**< Number of links to the root. */
        child,                            /**< First child, or zero. */
        last_child,                       /**< Last child, or zero. */
        next,                             /**< Next sibling, or zero. */
        prev,                             /**< Previous sibling, or zero. */
        replies,                          /**< Descendant count maintained on the root. */
        latest;                           /**< Most recent article ID maintained on the root. */
    uint64_t created;                     /**< Creation time copied from the record. */
    uint32_t board,                       /**< Current board. */
        origin;                           /**< Original board. */
    char author[BOARD_RECORD_AUTHOR + 1]; /**< Terminated author name. */
    char title[BOARD_RECORD_TITLE + 1];   /**< Current terminated title. */
    uint64_t body_offset;                 /**< Byte offset into the article store. */
    uint32_t body_size;                   /**< Body length in bytes. */
} Article;

/** @brief Source counters that invalidate cached visibility when they change. */
typedef struct {
    uint32_t articles, /**< Article count. */
        moderation,    /**< Moderation record count. */
        extras;        /**< Extras audit count. */
    size_t moves;      /**< Number of recorded moves. */
} BoardThreadGeneration;

/** @brief Zero-initialize the worker cache and supply a borrowed cell lookup. */
typedef struct {
    /** One-based IDs. An append borrows at most four cells together.
     * Longer walks keep only IDs across lookups. */
    Article *(*lookup)(uint32_t id);
    unsigned char *visibility;    /**< Owned flags indexed by article ID, or NULL. */
    size_t capacity;              /**< Allocated flag count, including the unused zero slot. */
    BoardThreadGeneration cached; /**< Source counters for the current flags. */
} BoardThreadIndex;

/** @brief Link a new article after its parent and earlier siblings are indexed.
 * @param[in,out] index Borrowed worker index with writable article cells.
 * @param[in] id New one-based ID with initialized parent and zeroed derived links.
 */
void board_thread_append(BoardThreadIndex *index, uint32_t id);

/** @brief Reconstruct links through the article boundary of a recorded move.
 * @param[in,out] index Borrowed worker index with the updated parent IDs.
 * @param[in] through Inclusive last ID to rebuild. Later cells are untouched.
 * @pre Each nonzero parent precedes its child. Advance the move count for visibility.
 */
void board_thread_rebuild(BoardThreadIndex *index, uint32_t through);

/** @brief Walk validated parent links without checking visibility.
 * @param[in] index Borrowed worker index with strictly decreasing nonzero parent IDs.
 * @param[in] id Existing article ID.
 * @param[in] root Existing ID at the top of the requested branch.
 * @return One for the branch root or any descendant, zero otherwise.
 */
int board_thread_contains(const BoardThreadIndex *index, uint32_t id, uint32_t root);

/** @brief Advance in depth-first order without applying visibility or ACL checks.
 * @param[in] index Borrowed worker index with valid links.
 * @param[in] id Existing article ID.
 * @return Next article ID within this thread, or zero at the end.
 */
uint32_t board_thread_next(const BoardThreadIndex *index, uint32_t id);

/** @brief Check ancestry, independently of board and member access.
 * @param[in,out] index Borrowed worker index that owns the reusable visibility cache.
 * @param[in] id Candidate article ID.
 * @param[in] count Current article count within the store limit.
 * @param[in] moves Current move count, used to invalidate stale ancestry.
 * @retval 1 Hidden or removed article or ancestor, invalid ID or cyclic ancestry.
 * @retval 0 No such restriction. The caller must still enforce access policy.
 * @retval -1 Cache allocation failed. Do not treat the article as visible.
 */
int board_thread_unavailable(BoardThreadIndex *index, uint32_t id, uint32_t count, size_t moves);

/** @brief Release the owned visibility cache after worker access has stopped.
 * @param[in,out] index Borrowed worker index. The cell lookup and article store survive.
 */
void board_thread_clear(BoardThreadIndex *index);

#endif
