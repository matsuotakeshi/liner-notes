/** @file
 * @brief Shared page selection for structured and line-v1 vault reports.
 */
#ifndef LINER_DOWNLOAD_REPORT_H
#define LINER_DOWNLOAD_REPORT_H

#include "download_core.h"

/** One selected report, owned by the caller. */
typedef struct {
    int history; /**< Nonzero selects the history member of data. */
    /** Only the selected page is valid on success. */
    union {
        DownloadHistory history; /**< Newest retained receipts first. */
        DownloadStats stats;     /**< Cumulative counts in file order. */
    } data;                      /**< Selected result and continuation. */
} DownloadReport;

/** @brief Read either management history or per-file statistics.
 * @param[in] vault Borrowed public vault for statistics. Unused for history.
 * @param[in] principal Resolved actor for the selected Core access check.
 * @param[in] history Nonzero selects newest-first receipt history.
 * @param[in] file File ID or zero for all files.
 * @param[in] cursor Zero to start or the previous continuation for this query.
 * @param[out] report Caller-owned page. Use only the selected union member on success.
 * @return DOWNLOAD_OK or the selected service's authorization, input or storage error.
 */
static inline DownloadOutcome download_report_read(Vault *vault, const Principal *principal,
                                                   int history, uint32_t file, uint32_t cursor,
                                                   DownloadReport *report) {
    report->history = history;
    if (history) {
        return download_core_history(principal, file, cursor, &report->data.history);
    }
    return download_core_stats(vault, principal, file, cursor, &report->data.stats);
}

/** @brief Preserve the full history cursor for the legacy END NEXT line.
 * @param[in] report Borrowed page from a successful download_report_read().
 * @return Continuation for the same query or zero at the end.
 */
static inline size_t download_report_next(const DownloadReport *report) {
    return report->history ? report->data.history.next : report->data.stats.next;
}

#endif
