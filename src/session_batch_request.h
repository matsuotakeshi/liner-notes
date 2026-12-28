#ifndef LINER_SESSION_BATCH_REQUEST_H
#define LINER_SESSION_BATCH_REQUEST_H
#include "batch_core.h"
#include "operation.h"

typedef enum { SESSION_BATCH_ADD, SESSION_BATCH_REMOVE, SESSION_BATCH_CLEAR } SessionBatchEdit;

/**
 * @brief Apply one decoded selection change after the caller's login and feature gates.
 * @param batch Caller-owned selection. No file operation is authorized or submitted here.
 * @param edit Requested operation. Only a new addition consumes a quota slot.
 * @param id Zero for clear, a positive vault file ID for add and remove.
 * @return 1 on success, including duplicate add and missing remove, 0 without changes otherwise.
 */
int session_batch_edit(BatchSelection *batch, SessionBatchEdit edit, uint32_t id);

/**
 * @brief Replace the current selection from a validated MATCH receipt.
 * @param batch Session selection whose remembered destination must survive.
 * @param feedback Borrowed batch match result, already routed by the caller.
 * @return Original IDs and count for strict response formatting, before capacity limiting.
 */
BatchIds session_batch_apply_match(BatchSelection *batch, const OperationFeedback *feedback);

/**
 * @brief Pack a board and file pattern for MATCH after route-specific validation.
 * @param request Caller-owned request. Preserve board, identity and other fields.
 * @param path Borrowed nonempty board name or "-", disjoint from the body.
 * @param pattern Borrowed nonempty pattern, possibly request->body.
 * @return 1 on success, 0 for missing or oversized fields without changing request.
 * @note The Web connector rejects embedded separators. RTBBS passes them to the worker.
 */
int session_batch_match_request(OperationRequest *request, const char *path, const char *pattern);

/**
 * @brief Fill just the operation, action, file ID and destination of a batch copy.
 * @param request Caller-owned request with any connector context already set.
 * @param batch Selection with a destination validated by batch_copy_begin.
 * @param next Nonzero file ID selected by batch_copy_begin or batch_copy_complete.
 * @note Does not submit the request or advance the selection. The worker checks access.
 */
void session_batch_copy_request(OperationRequest *request, const BatchSelection *batch,
                                uint32_t next);
/**
 * @brief Start or resume a copy using the selection's saved receipts.
 * @param request Caller-owned request. Its existing board and context survive.
 * @param batch Session selection. Only a successful worker receipt advances it.
 * @param path Borrowed destination, possibly request->body.
 * @return 1 for a prepared request, 0 for complete, -1 for invalid.
 *         The last two outcomes leave the request untouched.
 */
int session_batch_start_copy(OperationRequest *request, BatchSelection *batch, const char *path);
#endif
