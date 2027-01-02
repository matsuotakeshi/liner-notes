/**
 * @file catalog_update_scope.h
 * @brief Board-worker scope check shared by change preview and journal writes.
 */
#ifndef LINER_CATALOG_UPDATE_SCOPE_H
#define LINER_CATALOG_UPDATE_SCOPE_H
#include "catalog.h"
#include "moderation.h"

/**
 * @brief Check delegation against the live hierarchy for an already decoded change.
 *
 * Both the Core and the journal writer call this independently. Group recovery
 * also reaches the writer without an interactive preview. The caller remains
 * responsible for actor validation, hierarchy validity and storage health.
 * @param[in] actor Member requesting the change.
 * @param[in] board Decoded number of the board to create or update.
 * @param[in] parent Proposed parent, zero for a root.
 * @return Nonzero for an administrator or a delegate covering every required scope.
 */
static inline int catalog_update_in_scope(uint32_t actor, uint32_t board, uint32_t parent) {
    if (moderation_admin(actor)) {
        return 1;
    }
    /* A new board or a change of parent needs authority at the destination.
     * An existing board also needs authority in its current scope. */
    int exists = catalog_exists(board);
    if ((!exists || catalog_parent(board) != parent) && !catalog_sigop(parent, actor)) {
        return 0;
    }
    return !exists || catalog_sigop(board, actor);
}

#endif
