/** @file
 * @brief Shared page selection for structured and line-v1 vault reports.
 */
#ifndef LINER_DOWNLOAD_REPORT_H
#define LINER_DOWNLOAD_REPORT_H

#include "download_core.h"

typedef struct {
    int history;
    union {
        DownloadHistory history;
        DownloadStats stats;
    } data;
} DownloadReport;

/** Fetch exactly one page for the resolved principal. Only consume the selected
 * member on DOWNLOAD_OK. History and statistics enforce different access rules. */
static inline DownloadOutcome download_report_read(Vault *vault, const Principal *principal,
                                                   int history, uint32_t file, uint32_t cursor,
                                                   DownloadReport *report) {
    report->history = history;
    if (history) {
        return download_core_history(principal, file, cursor, &report->data.history);
    }
    return download_core_stats(vault, principal, file, cursor, &report->data.stats);
}

/** Preserve the full history cursor for the legacy END NEXT line. */
static inline size_t download_report_next(const DownloadReport *report) {
    return report->history ? report->data.history.next : report->data.stats.next;
}

#endif
