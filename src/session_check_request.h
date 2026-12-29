#ifndef LINER_SESSION_CHECK_REQUEST_H
#define LINER_SESSION_CHECK_REQUEST_H
#include "operation.h"
#include "traversal_core.h"

/**
 * @file
 * Build CHECK requests without submitting them. Callers supply a fresh request
 * and retain ownership of board selection, identity, pending flags and replies.
 */

/** Select a traversal using the existing command grammar. On invalid input the
 * selector still resets the key and scope, but no request is prepared. */
int session_check_start_request(OperationRequest *request, CheckTraversal *check, const char *kind,
                                uint32_t board);

/** Copy the current page of an active traversal without advancing its cursor. */
void session_check_page_request(OperationRequest *request, const CheckTraversal *check);

/** Return zero without touching the request until all pages have been consumed.
 * The caller must wait for the worker receipt before closing the traversal. */
int session_check_commit_request(OperationRequest *request, const CheckTraversal *check);

#endif
