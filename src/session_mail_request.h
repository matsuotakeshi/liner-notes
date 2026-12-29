#ifndef LINER_SESSION_MAIL_REQUEST_H
#define LINER_SESSION_MAIL_REQUEST_H

#include "mail_query.h"
#include "operation.h"
#include <string.h>

/**
 * @brief Fill the worker's mailbox listing fields without advancing the caller's cursor.
 * @param q Caller-owned request. The caller selects the mail operation and supplies
 *          the actor, display scope and any traversal window.
 * @param mode Listing mode, including NEWS for a CHECK traversal.
 * @param cursor First message to examine, zero for the initial page.
 * @param query Validated, disjoint text through MAIL_FILTER_BYTES, or the CHECK marker.
 *              NULL leaves the title untouched. An empty string explicitly clears it.
 */
static inline void session_mail_page_request(OperationRequest *q, MailListMode mode,
                                             uint32_t cursor, const char *query) {
    _Static_assert(sizeof(q->title) > MAIL_FILTER_BYTES, "mail filter must fit the request");
    q->action = 'L';
    q->number = (uint32_t)mode;
    q->cursor = cursor;
    if (query) {
        strcpy(q->title, query);
    }
}

#endif
