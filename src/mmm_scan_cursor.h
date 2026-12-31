#ifndef LINER_MMM_SCAN_CURSOR_H
#define LINER_MMM_SCAN_CURSOR_H

/** @file
 * @brief Session-owned position in an ordered, worker-projected scan list.
 *
 * A saved list with no readable boards stays empty. Board IDs here select
 * requests only. The worker checks access again for each request.
 */
#include "mmm_notes.h"

/** Board and mode copied from a worker result. */
typedef struct {
    uint32_t board;   /**< Candidate ID for another authorized request. */
    MmmScanMode mode; /**< Saved news, index or fallback preference. */
} MmmScanEntry;

/** Ordered session snapshot. An empty custom list never selects the default. */
typedef struct {
    int custom;     /**< Use the personal list, even when it has no readable rows. */
    int had_match;  /**< A page on the current board returned at least one row. */
    int fallback;   /**< Already switched this board to its fallback index. */
    unsigned count; /**< Number of copied entries. */
    unsigned at;    /**< Current position, equal to count after the last board. */
    MmmScanEntry entries[MMM_SCAN_MAX]; /**< Owned entries in scan order. */
} MmmScanCursor;

/**
 * @brief Copy ordered board IDs before the borrowed scan page expires.
 * @param boards Session-owned array with MMM_SCAN_MAX entries.
 * @param start Number of IDs to keep. Zero replaces the selection.
 * @param list Worker-projected rows. The caller handles default traversal.
 * @param count Receives the total including the prefix, even for an empty page.
 * @return One on success. Invalid arguments or insufficient room return zero
 *     and leave both outputs intact.
 */
int mmm_scan_copy_ids(uint32_t boards[MMM_SCAN_MAX], unsigned start, const MmmScanList *list,
                      unsigned *count);

/**
 * @brief Reset traversal and copy only board IDs and modes.
 * @param[out] scan Session cursor to replace.
 * @param[in] list Borrowed list, or NULL for the default traversal. An oversized
 *     list selects an empty personal traversal even if its custom flag is clear.
 */
void mmm_scan_begin(MmmScanCursor *scan, const MmmScanList *list);

/**
 * @brief Inspect the current personal destination without advancing.
 * @param[in] scan Initialized cursor.
 * @return Borrowed entry in scan, or NULL for default, empty or exhausted lists.
 *     Reacquire after advancing or replacing the cursor.
 */
const MmmScanEntry *mmm_scan_current(const MmmScanCursor *scan);

/** Page to request, including default and exhausted selections. */
typedef enum {
    MMM_TARGET_EMPTY,
    MMM_TARGET_DEFAULT,
    MMM_TARGET_NEWS,
    MMM_TARGET_INDEX
} MmmScanTarget;

/** Selection by value, independent of the cursor lifetime. */
typedef struct {
    MmmScanTarget target; /**< Request kind. */
    uint32_t board;       /**< Zero for default or empty. */
} MmmScanSelection;

/**
 * @brief Select a global or personal scan page without advancing the cursor.
 * @param scan Current session's ordered board selection.
 * @param streaming Nonzero for continuous or paused playback, which skips index mode.
 * @return Empty for an exhausted personal list. Only news and index carry a board ID.
 */
MmmScanSelection mmm_scan_select(const MmmScanCursor *scan, int streaming);

/**
 * @brief Test for another personal destination.
 * @param[in] scan Initialized cursor.
 * @return Nonzero if advancing would select another board.
 */
int mmm_scan_has_next(const MmmScanCursor *scan);

/**
 * @brief Move to the next board and reset match and fallback flags.
 * @param[in,out] scan Current session cursor.
 * @return One on advance. Zero leaves the position unchanged, even on the last board.
 */
int mmm_scan_advance(MmmScanCursor *scan);

/**
 * @brief Decide whether to skip an empty page in a manual MMM or MASH scan.
 * @param[in,out] scan Cursor for the page just received.
 * @param[in] count Number of rows on this page. Any match suppresses fallback.
 * @param[in] next Worker continuation. Exhaust it before trying an index or another board.
 * @return One to request another page at next instead of displaying this one.
 *     With a zero cursor, retry uses the fallback index once or advances to another board.
 *     Zero means display the result.
 */
int mmm_scan_retry(MmmScanCursor *scan, unsigned count, uint32_t next);

/**
 * @brief Compute the next position after displaying a page.
 * @param[in,out] scan Retire the current personal board at page end, even the last board.
 * @param[in] next Worker cursor, zero at page end.
 * @return A nonzero worker cursor unchanged. Otherwise one to start the next
 *     personal board or zero when done.
 */
uint32_t mmm_scan_continuation(MmmScanCursor *scan, uint32_t next);
#endif
