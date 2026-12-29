#ifndef LIST_NAVIGATION_PROTOCOL_H
#define LIST_NAVIGATION_PROTOCOL_H
#include <stddef.h>
#include "list_navigation_core.h"
typedef struct {
    int found;
    uint32_t next;
} ListContinuation;
/* Trusted worker text only. Preserve existing marker priority and scanf prefix
 * handling; not a parser or authorization check for arbitrary client commands. */
ListContinuation list_continuation_parse(const char *, int allow_text);

typedef struct {
    uint32_t target, cursor;
    int all;
} ReportArguments;

/**
 * @brief Decode an optional target or ALL and a single optional continuation.
 * @param arg Borrowed suffix. NULL means omitted. An empty string is invalid.
 * @param allow_cursor Nonzero for paged reports.
 * @param out Receives the parsed fields only on success.
 * @return One for valid syntax. The caller decides the scope of an omitted target.
 */
int report_arguments_parse(const char *arg, int allow_cursor, ReportArguments *out);

int report_navigation_command(const ReportNavigation *, char *out, size_t capacity);
void vault_children_response(VaultNavigation *, const char *text);
#endif
