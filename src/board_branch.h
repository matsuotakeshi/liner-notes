#ifndef LINER_BOARD_BRANCH_H
#define LINER_BOARD_BRANCH_H

/** @file
 * @brief Branch membership during a single move plan or replay.
 *
 * Both passes visit parents before children. Only IDs and membership are
 * retained. A slot collision falls back to the caller's own ancestry walk.
 */
#include <stdint.h>

/** @brief Bounded scratch space for one ascending scan. */
enum { BOARD_BRANCH_SLOTS = 128 /**< Entries retained by ID modulo this size. */ };

/** @brief A cached membership decision, valid only for the exact article ID. */
typedef struct {
    uint32_t id;  /**< One-based article number, zero if unused. */
    int selected; /**< Positive for a member of the branch, zero otherwise. */
} BoardBranchEntry;

/** @brief Caller-owned cache for one branch of an unchanged tree. */
typedef struct {
    uint32_t root; /**< First ID to inspect, included without a parent lookup. */
    BoardBranchEntry recent[BOARD_BRANCH_SLOTS]; /**< Recently visited articles. */
} BoardBranchScan;

/** @brief Select an article using the parent's result, including withdrawn parents.
 * @param[in,out] scan Zero-initialized except for root. Discard before changing any parent.
 * @param[in] id Current article in ascending ID order, at or after the chosen root.
 * @param[in] parent Parent ID from the current metadata, zero for a top-level article.
 * @param[in] contains Borrowed ancestry lookup for an evicted parent. Return negative on error.
 * @return One for members, zero for other articles, negative on invalid ancestry
 * or a failed lookup. Stop the scan on error.
 */
static inline int board_branch_select(BoardBranchScan *scan, uint32_t id, uint32_t parent,
                                      int (*contains)(uint32_t, uint32_t)) {
    int selected = id == scan->root;
    if (!selected && parent >= id) {
        return -1;
    }
    if (!selected && parent >= scan->root) {
        const BoardBranchEntry *entry = &scan->recent[parent % BOARD_BRANCH_SLOTS];
        selected = entry->id == parent ? entry->selected : contains(parent, scan->root);
        if (selected < 0) {
            return -1;
        }
    }
    scan->recent[id % BOARD_BRANCH_SLOTS] = (BoardBranchEntry){id, selected};
    return selected;
}

#endif
