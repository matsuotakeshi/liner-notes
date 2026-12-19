#ifndef LINER_BOARD_REQUEST_H
#define LINER_BOARD_REQUEST_H

/** @file
 * @brief Private request and result helpers for the single board worker.
 * Inputs and results belong to the current job. No pointers are retained.
 */
#include "operation.h"
#include "article_core.h"
#include "member_core.h"

/** Mark the job failed without discarding its other typed effects. */
void board_fail(BoardResult *result, const char *message);
/** Map rejected operations, including revocations, to legacy replies. */
void board_post_result(ArticleOutcome outcome, BoardResult *result);
void board_member_result(MemberOutcome outcome, BoardResult *result);

/** Decode the lower bound. Use it only if this function succeeds. */
int board_request_since(const BoardRequest *request, uint64_t *since);

/** Return the original body or the signed body in result->draft_body.
 * A null return means the failure is already recorded. Do not persist it.
 */
const char *board_signed_body(const BoardRequest *request, BoardResult *result);

#endif
