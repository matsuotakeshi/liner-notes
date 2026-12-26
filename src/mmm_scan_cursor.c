#include "mmm_scan_cursor.h"

int mmm_scan_copy_ids(uint32_t boards[MMM_SCAN_MAX], unsigned start, const MmmScanList *list,
                      unsigned *count) {
    if (!boards || !list || !count || start > MMM_SCAN_MAX || list->count > MMM_SCAN_MAX - start) {
        return 0;
    }
    for (unsigned i = 0; i < list->count; i++) {
        boards[start + i] = list->rows[i].board;
    }
    *count = start + list->count;
    return 1;
}

void mmm_scan_begin(MmmScanCursor *scan, const MmmScanList *list) {
    *scan = (MmmScanCursor){0};
    if (!list) {
        return;
    }
    scan->custom = list->custom != 0;
    if (list->count > MMM_SCAN_MAX) {
        scan->custom = 1;
        return;
    }
    scan->count = list->count;
    for (unsigned i = 0; i < scan->count; i++) {
        const MmmScanBoard *row = &list->rows[i];
        scan->entries[i] = (MmmScanEntry){row->board, row->mode};
    }
}

const MmmScanEntry *mmm_scan_current(const MmmScanCursor *scan) {
    return scan->custom && scan->at < scan->count ? &scan->entries[scan->at] : NULL;
}

MmmScanSelection mmm_scan_select(const MmmScanCursor *scan, int streaming) {
    if (!scan->custom) {
        return (MmmScanSelection){MMM_TARGET_DEFAULT, 0};
    }
    const MmmScanEntry *entry = mmm_scan_current(scan);
    if (!entry) {
        return (MmmScanSelection){MMM_TARGET_EMPTY, 0};
    }
    if (!streaming && (scan->fallback || entry->mode == MMM_SCAN_INDEX)) {
        return (MmmScanSelection){MMM_TARGET_INDEX, entry->board};
    }
    return (MmmScanSelection){MMM_TARGET_NEWS, entry->board};
}

int mmm_scan_has_next(const MmmScanCursor *scan) {
    return scan->custom && scan->at + 1 < scan->count;
}

static void finish_board(MmmScanCursor *scan) {
    scan->at++;
    scan->had_match = 0;
    scan->fallback = 0;
}

int mmm_scan_advance(MmmScanCursor *scan) {
    if (!mmm_scan_has_next(scan)) {
        return 0;
    }
    finish_board(scan);
    return 1;
}

int mmm_scan_retry(MmmScanCursor *scan, unsigned count, uint32_t next) {
    if (count) {
        scan->had_match = 1;
        return 0;
    }
    if (next) {
        return 1;
    }
    const MmmScanEntry *entry = mmm_scan_current(scan);
    if (entry && entry->mode == MMM_SCAN_FALLBACK && !scan->had_match && !scan->fallback) {
        scan->fallback = 1;
        return 1;
    }
    return mmm_scan_advance(scan);
}

uint32_t mmm_scan_continuation(MmmScanCursor *scan, uint32_t next) {
    if (next || !mmm_scan_current(scan)) {
        return next;
    }
    finish_board(scan);
    return scan->at < scan->count ? 1 : 0;
}
