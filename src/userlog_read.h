#ifndef LINER_USERLOG_READ_H
#define LINER_USERLOG_READ_H

/** @file
 * @brief Query the runtime connection ledger without opening or updating it.
 *
 * Read on the runtime thread. The caller must authorize the account and scope
 * before requesting a report. Use a returned cursor with the same scope and
 * view. An empty page can have a continuation when the scan budget runs out.
 * Cursors are positions in the current ledger, not permanent event IDs.
 */
#include "userlog_types.h"
#include <stddef.h>

/**
 * @brief Look up the last recorded login for a verified member.
 * @param user Member ID.
 * @return Recorded login timestamp, or zero if disabled, absent or out of range.
 */
uint64_t userlog_last_login(uint32_t user);

/**
 * @brief Copy a reverse chronological event page or a single usage summary.
 * @param user Member filter. Validated even for a combined report.
 * @param cursor Zero starts at the newest event. Checked even for statistics.
 * @param all Nonzero selects the authorized combined scope.
 * @param stats Nonzero selects totals including uncheckpointed time.
 * @param now Monotonic milliseconds for active sessions.
 * @param page Caller-owned output, cleared before validation. No borrowed rows.
 * @return NULL on success, otherwise a static diagnostic including CRLF.
 */
const char *userlog_snapshot(uint32_t user, uint32_t cursor, int all, int stats, uint64_t now,
                             UserlogReport *page);

/**
 * @brief Copy login sessions from newest to oldest within the scan budget.
 * @param user Member filter. Validated even for the combined scope.
 * @param cursor Zero starts at the newest event or pass the previous continuation.
 * @param all Nonzero selects the authorized combined scope.
 * @param now Monotonic milliseconds for active sessions.
 * @param page Caller-owned output, cleared before validation. No borrowed rows.
 * @return NULL on success, otherwise a static diagnostic including CRLF.
 */
const char *userlog_session_page(uint32_t user, uint32_t cursor, int all, uint64_t now,
                                 UserlogSessionPage *page);

/**
 * @brief Format the session table as a RAW page.
 * @param user Member filter.
 * @param cursor Zero for the first page or a returned continuation.
 * @param all Nonzero selects the authorized combined scope.
 * @param now Monotonic milliseconds for active sessions.
 * @param out Caller buffer. An oversized page yields an empty string if size
 *        permits. A diagnostic may be truncated.
 * @param size Buffer capacity including NUL. Zero writes nothing.
 */
void userlog_table(uint32_t user, uint32_t cursor, int all, uint64_t now, char *out, size_t size);

/**
 * @brief Format a RAW event page or a single statistics response.
 * @param user Member filter.
 * @param cursor Zero for the first page or a returned continuation.
 * @param all Nonzero selects the authorized combined scope.
 * @param stats Nonzero selects statistics without a continuation.
 * @param now Monotonic milliseconds for active sessions.
 * @param out Caller buffer. An oversized event page yields an empty string if
 *        size permits. Statistics and diagnostics may be truncated.
 * @param size Buffer capacity including NUL. Zero writes nothing.
 */
void userlog_report(uint32_t user, uint32_t cursor, int all, int stats, uint64_t now, char *out,
                    size_t size);

#endif
