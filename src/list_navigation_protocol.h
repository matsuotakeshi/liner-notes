#ifndef LIST_NAVIGATION_PROTOCOL_H
#define LIST_NAVIGATION_PROTOCOL_H

/** @file
 * @brief Report arguments, continuation requests and legacy worker responses.
 */
#include <stddef.h>
#include "list_navigation_core.h"

/** Marker presence is independent of a valid nonzero continuation. */
typedef struct {
    int found;     /**< A recognized marker was present. */
    uint32_t next; /**< Parsed cursor, zero if missing or unreadable. */
} ListContinuation;

/**
 * @brief Parse a marker in trusted worker output, retaining legacy numeric prefix handling.
 * @param[in] text Borrowed NUL-terminated response. END NEXT takes precedence.
 * @param[in] allow_text Nonzero to also recognize END TEXT NEXT after CRLF.
 * @return Marker and cursor by value. A malformed number still leaves the marker present.
 */
ListContinuation list_continuation_parse(const char *text, int allow_text);

/** Parsed command fields before the caller resolves the requested scope. */
typedef struct {
    uint32_t target; /**< Positive subject number, or zero when absent or ALL. */
    uint32_t cursor; /**< Positive continuation, or zero when absent. */
    int all;         /**< Nonzero only for explicit ALL. */
} ReportArguments;

/**
 * @brief Decode an optional target or ALL and a single optional continuation.
 * @param arg Borrowed suffix. NULL means omitted. An empty string is invalid.
 * @param allow_cursor Nonzero for paged reports.
 * @param out Receives the parsed fields only on success.
 * @return One for valid syntax. The caller decides the scope of an omitted target.
 */
int report_arguments_parse(const char *arg, int allow_cursor, ReportArguments *out);

/**
 * @brief Format the next report command without dispatching it.
 * @param[in] r Borrowed report selection and cursor.
 * @param[out] out Caller buffer, cleared on failure if capacity is nonzero.
 * @param[in] capacity Available bytes including the terminator. Zero leaves out untouched.
 * @return 1 on success, 0 for an unsupported report or formatting failure.
 */
int report_navigation_command(const ReportNavigation *r, char *out, size_t capacity);

/**
 * @brief Replace the child view from a trusted legacy response.
 * @param[in,out] v Session vault state. Current path and pending selection are retained.
 * @param[in] text Borrowed NUL-terminated CRLF response with consecutive CHILD rows.
 */
void vault_children_response(VaultNavigation *v, const char *text);
#endif
