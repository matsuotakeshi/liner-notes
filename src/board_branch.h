#ifndef LINER_BOARD_BRANCH_H
#define LINER_BOARD_BRANCH_H

/** @file
 * @brief Branch membership during a single move plan or replay.
 *
 * Both passes visit parents before children. Only IDs and membership are
 * retained. A slot collision falls back to the caller's own ancestry walk.
 */
#include <stdint.h>

enum { BOARD_BRANCH_SLOTS = 128 };

typedef struct {
    uint32_t id;
    int selected;
} BoardBranchEntry;

typedef struct {
    uint32_t root;
    BoardBranchEntry recent[BOARD_BRANCH_SLOTS];
} BoardBranchScan;

/** Select an article using the parent's result, including withdrawn parents.
 * @param scan Zero-initialized except for root. Discard before changing any parent.
 * @param id Current article, at or after the chosen root.
 * @param parent Parent ID from the current metadata, zero for a top-level article.
 * @param contains Test an older ancestor against the root if its slot was reused.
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
