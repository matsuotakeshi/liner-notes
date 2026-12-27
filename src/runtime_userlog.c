#include "runtime_userlog.h"
#include "userlog_read.h"
#include <stdio.h>

/* Commit the page and cursor together. Statistics are a single response. */
static const char *history_page(BoardResult *result, uint64_t now) {
    const ActivityLogRequest *request = &result->userlog_request;
    uint32_t next;
    if (request->kind == ACTIVITY_TABLE) {
        UserlogSessionPage page;
        const char *error =
            userlog_session_page(request->target, request->cursor, request->all, now, &page);
        if (error) {
            return error;
        }
        OPERATION_PAGE(result, USERTABLE, usertable, page);
        next = page.next;
    } else {
        int stats = request->kind == ACTIVITY_STATS;
        UserlogReport page;
        const char *error =
            userlog_snapshot(request->target, request->cursor, request->all, stats, now, &page);
        if (error) {
            return error;
        }
        if (stats) {
            OPERATION_PAGE(result, USERSTATS, userlog, page);
            return NULL;
        }
        OPERATION_PAGE(result, USERLOG, userlog, page);
        next = page.next;
    }
    result->feedback.page_found = 1;
    result->feedback.page_next = next;
    return NULL;
}

void runtime_userlog_result(BoardResult *result, uint64_t now) {
    const ActivityLogRequest *request = &result->userlog_request;
    if (result->structured) {
        const char *error = history_page(result, now);
        if (error) {
            result->feedback.failed = 1;
            snprintf(result->text, sizeof(result->text), "%s", error);
        }
    } else if (request->kind == ACTIVITY_TABLE) {
        userlog_table(request->target, request->cursor, request->all, now, result->text,
                      sizeof(result->text));
    } else {
        userlog_report(request->target, request->cursor, request->all,
                       request->kind == ACTIVITY_STATS, now, result->text, sizeof(result->text));
    }
}
