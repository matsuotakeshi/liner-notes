#ifndef LINER_BOARD_REQUEST_H
#define LINER_BOARD_REQUEST_H

/** @file
 * @brief Private request and result helpers for the single board worker.
 * Inputs and results belong to the current job. No pointers are retained.
 */
#include "operation.h"
#include "article_core.h"
#include "member_core.h"

/** @brief Record the same continuation cursor in typed feedback and the legacy trailer.
 * @param[in,out] result Job result containing the completed rows.
 * @param[in] used Bytes already written. Leave room for the complete trailer and NUL.
 * @param[in] next Continuation position, zero for the last page.
 */
void board_end_listing(BoardResult *result, size_t used, uint32_t next);

/** @brief Mark failure without discarding other typed effects.
 * @param[in,out] result Job result whose feedback and reply text are updated.
 * @param[in] message Borrowed terminated error text, separate from the result buffer.
 */
void board_fail(BoardResult *result, const char *message);
/** @brief Pair a revocation error with the session effect after the caller checks the epoch.
 * @param[in,out] result Job result for an operation that reports both effects.
 */
void board_fail_revoked(BoardResult *result);
/** @brief Handle revocation and shared storage failures before operation-specific mapping.
 * @param[in] outcome Article Core outcome.
 * @param[in,out] result Job result, unchanged for an unhandled outcome.
 * @return Nonzero if the error was recorded, zero if the caller must handle the outcome.
 */
int board_article_common_failure(ArticleOutcome outcome, BoardResult *result);
/** @brief Map a failed post or signature lookup to its legacy reply and typed effects.
 * @param[in] outcome Rejected operation. The caller handles success.
 * @param[in,out] result Job result receiving the failure.
 */
void board_post_result(ArticleOutcome outcome, BoardResult *result);
/** @brief Map a member failure unless the caller requires a custom response.
 * @param[in] outcome Member Core outcome.
 * @param[in,out] result Job result, unchanged on success.
 * @return Zero on success, one after recording a failure.
 */
int board_member_failed(MemberOutcome outcome, BoardResult *result);
/** @brief Publish a confirmed mail setting without changing draft revisions or unread counts.
 * @param[in,out] result Job result receiving the notification fields.
 * @param[in] notification Confirmed user, denial setting and revision.
 */
void board_publish_mail_notify(BoardResult *result, MemberMailNotify notification);

/** @brief Existing article operations with different failure replies. */
typedef enum {
    BOARD_TARGET_READ,       /**< Read an article or its placeholder. */
    BOARD_TARGET_MODERATION, /**< Hide or restore an article. */
    BOARD_TARGET_EDIT        /**< Withdraw or retitle an article. */
} BoardArticleTarget;

/** @brief Report a rejected operation on an existing article without selecting or logging it.
 * @param[in,out] result Job result receiving the failure.
 * @param[in] target Operation family, distinct from posting with a parent.
 * @param[in] status Failure after the caller handled success and confirmation.
 */
void board_article_failure(BoardResult *result, BoardArticleTarget target, ArticleOutcome status);

/** @brief Decode the lower bound from an explicit range or a legacy date filter.
 * @param[in] request Borrowed request with range fields or a date in the title.
 * @param[out] since Caller-owned timestamp. Use only on success.
 * @return Nonzero for an explicit range or a successfully decoded date.
 */
int board_request_since(const BoardRequest *request, uint64_t *since);

/** @brief Prepare the request body with the authenticated actor's optional signature.
 * @param[in] request Borrowed request with the actor, body and opt-in flag.
 * @param[in,out] result Supplies draft_body storage and records any failure.
 * @return Borrowed request body or result draft_body. Consume before reusing either job buffer.
 * A NULL return indicates a recorded failure. Do not persist a body in that case.
 */
const char *board_signed_body(const BoardRequest *request, BoardResult *result);

#endif
