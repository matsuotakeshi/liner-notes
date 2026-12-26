#ifndef LINER_MMM_SCAN_CURSOR_H
#define LINER_MMM_SCAN_CURSOR_H

/** @file
 * @brief Session-owned position in an ordered, worker-projected scan list.
 *
 * A saved list with no readable boards stays empty. Board IDs here select
 * requests only. The worker checks access again for each request.
 */
#include "mmm_notes.h"

typedef struct {
    uint32_t board;
    MmmScanMode mode;
} MmmScanEntry;

typedef struct {
    int custom, had_match, fallback;
    unsigned count, at;
    MmmScanEntry entries[MMM_SCAN_MAX];
} MmmScanCursor;

/**
 * @brief Copy ordered board IDs before the borrowed scan page expires.
 * @param boards Session-owned array with MMM_SCAN_MAX entries.
 * @param start Number of IDs to keep. Zero replaces the selection.
 * @param list Worker-projected rows. The caller handles default traversal.
 * @param count Receives the total including the prefix, even for an empty page.
 * @return Zero for invalid arguments or insufficient room, leaving both outputs intact.
 */
int mmm_scan_copy_ids(uint32_t boards[MMM_SCAN_MAX], unsigned start, const MmmScanList *list,
                      unsigned *count);

/** Copy only IDs and modes. NULL selects the default traversal. */
void mmm_scan_begin(MmmScanCursor *scan, const MmmScanList *list);
/** Returns NULL for a default or exhausted list. */
const MmmScanEntry *mmm_scan_current(const MmmScanCursor *scan);

typedef enum {
    MMM_TARGET_EMPTY,
    MMM_TARGET_DEFAULT,
    MMM_TARGET_NEWS,
    MMM_TARGET_INDEX
} MmmScanTarget;

typedef struct {
    MmmScanTarget target;
    uint32_t board;
} MmmScanSelection;

/**
 * @brief Select a global or personal scan page without advancing the cursor.
 * @param scan Current session's ordered board selection.
 * @param streaming Nonzero for continuous playback, including a paused stream.
 * @return Empty for an exhausted personal list. Only news and index carry a board ID.
 */
MmmScanSelection mmm_scan_select(const MmmScanCursor *scan, int streaming);

int mmm_scan_has_next(const MmmScanCursor *scan);
/** Move only if another board exists. Keep the last board on failure. */
int mmm_scan_advance(MmmScanCursor *scan);
/** For manual MMM/MASH pages, request another page at next instead of
 * displaying this one. Zero starts a fallback index or the next board. */
int mmm_scan_retry(MmmScanCursor *scan, unsigned count, uint32_t next);
/** Continuation after displaying a page. Retire even the final board. */
uint32_t mmm_scan_continuation(MmmScanCursor *scan, uint32_t next);
#endif
