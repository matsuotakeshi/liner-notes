#ifndef BOARD_TOPOLOGY_REPOSITORY_H
#define BOARD_TOPOLOGY_REPOSITORY_H
#include <stdint.h>
#include <stddef.h>

/**
 * @file
 * @brief Article snapshots and durable board mutations owned by one worker.
 *
 * The Core supplies authorized plans. The repository owns persistence and
 * replay. Metadata copies never borrow pointers from the article index.
 */

/** @brief Metadata used to select a branch and compute quota. */
typedef struct {
    uint32_t board;  /**< Current board ID. */
    uint32_t parent; /**< Parent article ID, zero for a thread root. */
    uint32_t root;   /**< Thread root ID. */
    uint32_t bytes;  /**< Article body size. */
    int removed;     /**< Withdrawn articles retain ancestry but consume no quota. */
} BoardTopologyArticle;

/** @brief One board in a durable subtree deletion plan. */
typedef struct {
    uint32_t board; /**< Board ID to withdraw. */
    uint32_t depth; /**< Catalog depth used to process children before parents. */
} BoardDeletion;

/**
 * @brief Capture the current upper bound for article traversal.
 * @return Article count including withdrawn entries.
 */
uint32_t board_topology_repository_count(void);

/**
 * @brief Copy one article's current topology from the index.
 * @param[in] id One-based article ID.
 * @param[out] out Required destination, zeroed on failure.
 * @return 1 on success or 0 for an invalid ID or unavailable metadata.
 */
int board_topology_repository_article(uint32_t id, BoardTopologyArticle *out);

/**
 * @brief Check the worker's settings connection.
 * @return Nonzero if the store is open and has no recorded failure.
 */
int board_topology_repository_ready(void);

/**
 * @brief Record an empty board deletion and compact the access log.
 * @param[in] board Board already checked by the Core.
 * @param[in] actor Administrator's member ID.
 * @return 1 on success or 0 on failure, marking the access journal broken.
 */
int board_topology_repository_delete(uint32_t board, uint32_t actor);

/**
 * @brief Append a move event and apply it to the open index without reassigning IDs.
 * @param[in] actor Administrator's member ID.
 * @param[in] from Source board.
 * @param[in] to Destination board.
 * @param[in] root Article at the head of the selection.
 * @param[in] through Article count used in preflight. It must still match the index.
 * @param[in] branch Nonzero records a branch move (S), zero a thread move (M).
 * @return 1 after successful application or 0 for a changed bound or storage error.
 */
int board_topology_repository_move(uint32_t actor, uint32_t from, uint32_t to, uint32_t root,
                                   uint32_t through, int branch);

/**
 * @brief Resume pending deletions deepest first, then by board number.
 * Startup handles access log pruning separately.
 * @return 1 after all targets are complete or 0 at the first error.
 */
int board_topology_repository_recover(void);

/**
 * @brief Commit the entire deletion plan before replay and access log compaction.
 * @param[in] actor Administrator's member ID.
 * @param[in] plan Authorized targets borrowed for this call.
 * @param[in] count Number of targets in plan.
 * @return 1 on completion or 0 on error. A committed plan survives replay failure.
 */
int board_topology_repository_cascade(uint32_t actor, const BoardDeletion *plan, size_t count);
#endif
