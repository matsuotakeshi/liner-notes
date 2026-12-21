#ifndef LINER_BOARD_REQUEST_H
#define LINER_BOARD_REQUEST_H

/** @file
 * @brief Private request and result helpers for the single board worker.
 * Inputs and results belong to the current job. No pointers are retained.
 */
#include "operation.h"
#include "article_core.h"
#include "member_core.h"

/* Existing Z request numbers. Keep the profile field mapping independent of dispatch order. */
enum {
    EXTRA_WITHDRAW = 1,
    EXTRA_RETITLE = 2,
    EXTRA_FIND = 3,
    EXTRA_SCAN = 4,
    EXTRA_DIRECT = 5,
    EXTRA_BOARD_INFO = 6,
    EXTRA_PROFILE = 7,
    EXTRA_HANDLE = 8,
    EXTRA_BIO = 9,
    EXTRA_PROFILES = 10,
    EXTRA_NEWS = 11,
    EXTRA_LOCATION = 12,
    EXTRA_OCCUPATION = 13,
    EXTRA_INTERESTS = 14,
    EXTRA_WEBSITE = 15,
    EXTRA_CONTACT = 16,
    EXTRA_AUTHOR_PROFILE = 17
};

/** Finish a bounded worker page with the same cursor in both result formats. */
void board_end_listing(BoardResult *result, size_t used, uint32_t next);

/** Mark the job failed without discarding its other typed effects. */
void board_fail(BoardResult *result, const char *message);
/** Pair the legacy revocation error with the typed session effect.
 * Use only for requests that return both, after the caller checks the epoch. */
void board_fail_revoked(BoardResult *result);
/** Map rejected operations, including revocations, to legacy replies. */
void board_post_result(ArticleOutcome outcome, BoardResult *result);
/** Return zero without touching the result on success. On failure, set the
 * standard member error and return one. Callers handle operation-specific overrides. */
int board_member_failed(MemberOutcome outcome, BoardResult *result);
/** Publish only a confirmed setting. Draft revisions and unread counts are independent. */
void board_publish_mail_notify(BoardResult *result, MemberMailNotify notification);

/* These operations target an existing article. Posting uses a parent instead. */
typedef enum { BOARD_TARGET_READ, BOARD_TARGET_MODERATION, BOARD_TARGET_EDIT } BoardArticleTarget;

/** Report a rejected read, HIDE/RESTORE or WITHDRAW/RETITLE. The caller handles
 * success and confirmation. This does not select, authorize or log an article. */
void board_article_failure(BoardResult *result, BoardArticleTarget target, ArticleOutcome status);

/** Decode the lower bound. Use it only if this function succeeds. */
int board_request_since(const BoardRequest *request, uint64_t *since);

/** Return the original body or the signed body in result->draft_body.
 * A null return means the failure is already recorded. Do not persist it.
 */
const char *board_signed_body(const BoardRequest *request, BoardResult *result);

#endif
