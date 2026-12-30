#ifndef LINER_BOARD_TRAVERSAL_H
#define LINER_BOARD_TRAVERSAL_H

/** @file
 * @brief Note browsing, scan lists and related preferences for the single board worker.
 * The worker owns both arguments. No request or result pointer escapes the call.
 * Each entry point consumes its operation even when the Core rejects it.
 */
#include "operation.h"
#include <string.h>

/**
 * @brief Resolve an ordinary board for automatic scans and subscription settings.
 * @param actor Borrowed identity and grants, rechecked for each candidate.
 * @param board Catalog ID selected by the caller.
 * @param entry Caller-owned output, usable only on ARTICLE_OK.
 * @return ARTICLE_BOARD_DENIED also excludes menus and password boards.
 *         Propagate all other errors so a scan cannot publish a partial result.
 */
static inline ArticleOutcome board_scan_target(const ArticleActor *actor, uint32_t board,
                                               ArticleBoardEntry *entry) {
    ArticleOutcome outcome = article_enter_board(actor, board, entry);
    if (outcome == ARTICLE_OK && (entry->password_board || entry->menu)) {
        return ARTICLE_BOARD_DENIED;
    }
    return outcome;
}

/**
 * @brief Append one authorized board without choosing a pagination policy.
 * @param list Caller-owned page, unchanged if full.
 * @param board Catalog ID used to select the target.
 * @param entry Borrowed board information from a successful lookup.
 * @return One on insertion, zero if the caller must reject or continue the page.
 */
static inline int board_scan_append(MmmScanList *list, uint32_t board,
                                    const ArticleBoardEntry *entry) {
    if (list->count >= MMM_SCAN_MAX) {
        return 0;
    }
    MmmScanBoard *row = &list->rows[list->count];
    _Static_assert(sizeof(row->title) == sizeof(entry->title), "board scan title size");
    row->board = board;
    memcpy(row->title, entry->title, sizeof(row->title));
    list->count++;
    return 1;
}

/** Handle BOARD_NOTE_VIEW, including MMM rules and the separate BIG-Model list. */
void board_note_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_WWIV, keeping the menu flags independent of the file date. */
void board_wwiv_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_ERIKA, including append pages and the member's display mode. */
void board_erika_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_WANI queries, subscriptions, views and sequencer operations. */
void board_wani_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_NET_COCK header reads, subscriptions, mode and scan windows. */
void board_net_cock_execute(const BoardRequest *request, BoardResult *result);

/** Handle BOARD_VS pages, target masks and per-board or global pointer updates. */
void board_vs_execute(const BoardRequest *q, BoardResult *r);

#endif
