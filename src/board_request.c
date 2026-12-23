#define _POSIX_C_SOURCE 200809L
#include "board_request.h"
#include "date_filter.h"
#include "runtime_limits.h"
#include <stdio.h>
#include <string.h>

void board_fail(BoardResult *r, const char *message) {
    r->feedback.failed = 1;
    snprintf(r->text, sizeof(r->text), "%s", message);
}

void board_fail_revoked(BoardResult *result) {
    result->revoked = 1;
    board_fail(result, "ERR session revoked\r\n");
}

void board_end_listing(BoardResult *r, size_t used, uint32_t next) {
    r->feedback.page_found = 1;
    r->feedback.page_next = next;
    snprintf(r->text + used, sizeof(r->text) - used, "END NEXT %u\r\n", next);
}

int board_article_common_failure(ArticleOutcome result, BoardResult *r) {
    switch (result) {
    case ARTICLE_REVOKED:
        board_fail_revoked(r);
        break;
    case ARTICLE_MEMBER_STORAGE:
        board_fail(r, "ERR member storage unavailable\r\n");
        break;
    case ARTICLE_MODERATION_STORAGE:
        board_fail(r, "ERR moderation storage unavailable\r\n");
        break;
    case ARTICLE_POLICY_STORAGE:
        board_fail(r, "ERR board policy storage\r\n");
        break;
    case ARTICLE_EXTRAS_STORAGE:
        board_fail(r, "ERR extras storage\r\n");
        break;
    default:
        return 0;
    }
    return 1;
}

void board_post_result(ArticleOutcome result, BoardResult *r) {
    switch (result) {
    case ARTICLE_LOGIN_REQUIRED:
        board_fail(r, "ERR login required\r\n");
        break;
    case ARTICLE_ADMIN_REQUIRED:
        board_fail(r, "ERR admin required\r\n");
        break;
    case ARTICLE_INVALID_QUERY:
        board_fail(r, "ERR command\r\n");
        break;
    case ARTICLE_SETTINGS_STORAGE:
        board_fail(r, "ERR settings storage\r\n");
        break;
    case ARTICLE_BOARD_DENIED:
        board_fail(r, "ERR board unavailable\r\n");
        break;
    case ARTICLE_POSTING_DENIED:
        board_fail(r, "ERR posting denied\r\n");
        break;
    case ARTICLE_NOT_FOUND:
        board_fail(r, "ERR no parent\r\n");
        break;
    case ARTICLE_HIDDEN:
        board_fail(r, "ERR article hidden\r\n");
        break;
    case ARTICLE_LEGACY_BOARDS:
        board_fail(r, "ERR multiple boards need RTBOARD4\r\n");
        break;
    case ARTICLE_LEGACY_MEMBERS:
        board_fail(r, "ERR member posting needs RTBOARD3\r\n");
        break;
    case ARTICLE_BODY_LIMIT:
        board_fail(r, "ERR body limit\r\n");
        break;
    case ARTICLE_FULL:
        board_fail(r, "ERR board full\r\n");
        break;
    case ARTICLE_INVALID_DRAFT:
        board_fail(r, "ERR draft\r\n");
        break;
    case ARTICLE_DRAFT_CONFLICT:
        board_fail(r, "ERR draft conflict\r\n");
        break;
    case ARTICLE_LEGACY_BODY:
        board_fail(r, "ERR legacy board capacity; compact to RTBOARD4 first\r\n");
        break;
    case ARTICLE_POST_UNAVAILABLE:
        board_fail(r, "ERR storage unavailable\r\n");
        break;
    case ARTICLE_POST_UNCERTAIN:
        board_fail(r, "ERR storage uncertain; restart inspection required\r\n");
        break;
    default:
        if (!board_article_common_failure(result, r)) {
            board_fail(r, "ERR article storage\r\n");
        }
        break;
    }
}

/* Only WITHDRAW and RETITLE expose edit-specific failures to the client. */
static void article_edit_failure(BoardResult *result, ArticleOutcome status) {
    switch (status) {
    case ARTICLE_HIDDEN:
    case ARTICLE_POSTING_DENIED:
    case ARTICLE_BOARD_DENIED:
    case ARTICLE_SETTINGS_STORAGE:
        board_post_result(status, result);
        return;
    case ARTICLE_OWNER_REQUIRED:
        board_fail(result, "ERR article owner\r\n");
        return;
    case ARTICLE_IMPORTED:
        board_fail(result, "ERR imported article; use HIDE for local moderation\r\n");
        return;
    case ARTICLE_LINK_STORAGE:
        board_fail(result, "ERR link storage; restart inspection required\r\n");
        return;
    case ARTICLE_INVALID_TITLE:
        board_fail(result, "ERR title 1..80 bytes, no controls\r\n");
        return;
    case ARTICLE_MODERATION_WRITE:
        board_fail(result, "ERR moderation storage uncertain\r\n");
        return;
    case ARTICLE_INVALID_QUERY:
        board_fail(result, "ERR search query\r\n");
        return;
    case ARTICLE_INVALID_CURSOR:
        board_fail(result, "ERR search cursor\r\n");
        return;
    case ARTICLE_READ_STATE_STORAGE:
        board_fail(result, "ERR read-state storage\r\n");
        return;
    case ARTICLE_MANAGEMENT_INVALID:
        board_fail(result, "ERR command\r\n");
        return;
    case ARTICLE_CATALOG_STORAGE:
        board_fail(result, "ERR catalog storage\r\n");
        return;
    default:
        board_fail(result, "ERR article storage\r\n");
        return;
    }
}

void board_article_failure(BoardResult *result, BoardArticleTarget target, ArticleOutcome status) {
    if (board_article_common_failure(status, result)) {
        return;
    }
    if (status == ARTICLE_NOT_FOUND) {
        board_fail(result, "ERR no article\r\n");
        return;
    }
    if (status == ARTICLE_ADMIN_REQUIRED) {
        board_post_result(status, result);
        return;
    }

    /* Reads can return withdrawn placeholders. Only changes reject a
     * withdrawn target or require a member login in this reply family. */
    if (target == BOARD_TARGET_READ) {
        board_fail(result, "ERR article storage\r\n");
    } else if (status == ARTICLE_LOGIN_REQUIRED) {
        board_post_result(status, result);
    } else if (status == ARTICLE_WITHDRAWN_TARGET) {
        board_fail(result, "ERR article withdrawn\r\n");
    } else if (target == BOARD_TARGET_MODERATION) {
        board_fail(result, "ERR moderation storage uncertain\r\n");
    } else {
        article_edit_failure(result, status);
    }
}

void board_publish_mail_notify(BoardResult *r, MemberMailNotify notification) {
    r->mail_notify_user = notification.user;
    r->mail_notify_deny = notification.deny;
    r->mail_notify_revision = notification.revision;
}

int board_member_failed(MemberOutcome result, BoardResult *r) {
    switch (result) {
    case MEMBER_CORE_OK:
        return 0;
    case MEMBER_CORE_REVOKED:
        board_fail_revoked(r);
        break;
    case MEMBER_CORE_ADMIN_REQUIRED:
        board_fail(r, "ERR admin required\r\n");
        break;
    case MEMBER_CORE_NOT_FOUND:
        board_fail(r, "ERR no member\r\n");
        break;
    case MEMBER_CORE_LOGIN_REQUIRED:
        board_fail(r, "ERR login required\r\n");
        break;
    case MEMBER_CORE_RIGHTS_INVALID:
        board_fail(r, "ERR rights syntax\r\n");
        break;
    case MEMBER_CORE_PREFERENCES:
        board_fail(r, "ERR preferences\r\n");
        break;
    case MEMBER_CORE_PROFILE_TEXT:
        board_fail(r, "ERR profile text\r\n");
        break;
    case MEMBER_CORE_PROFILE_UNAVAILABLE:
        board_fail(r, "ERR profile unavailable\r\n");
        break;
    case MEMBER_CORE_PROFILE_SEARCH_DENIED:
        board_fail(r, "ERR profile search permission\r\n");
        break;
    case MEMBER_CORE_APPLICATION_INVALID:
        board_fail(r, "ERR command\r\n");
        break;
    case MEMBER_CORE_SETTINGS_STORAGE:
        board_fail(r, "ERR settings storage\r\n");
        break;
    case MEMBER_CORE_PROFILE_EDIT:
        board_fail(r, "ERR profile permission or value\r\n");
        break;
    case MEMBER_CORE_PROFILE_ADMINISTRATOR:
        board_fail(r, "ERR profile administrator required\r\n");
        break;
    case MEMBER_CORE_PASSWORD:
        board_fail(r, "ERR password change\r\n");
        break;
    case MEMBER_CORE_STATE:
        board_fail(r, "ERR member state\r\n");
        break;
    case MEMBER_CORE_PROTECTED:
        board_fail(r, "ERR protected member\r\n");
        break;
    case MEMBER_CORE_EXTRAS_STORAGE:
        board_fail(r, "ERR extras storage\r\n");
        break;
    case MEMBER_CORE_MODERATION_UNCERTAIN:
        board_fail(r, "ERR moderation storage uncertain\r\n");
        break;
    case MEMBER_CORE_MODERATION_STORAGE:
        board_fail(r, "ERR moderation storage unavailable\r\n");
        break;
    default:
        board_fail(r, "ERR member storage unavailable\r\n");
        break;
    }
    return 1;
}

/* Explicit ranges are already timestamps. Only legacy requests supply a date to parse. */
int board_request_since(const BoardRequest *q, uint64_t *since) {
    if (q->until) {
        *since = q->since;
        return 1;
    }
    return date_filter(q->title, since);
}

/* The request opts in. The worker loads only the authenticated actor's
 * current signature and validates the combined body before any durable write. */
const char *board_signed_body(const BoardRequest *q, BoardResult *r) {
    if (!q->append_signature || !*q->body) {
        return q->body;
    }
    MmmSignature signature;
    ArticleActor actor = {q->user, q->user_epoch, q->board_grants};
    ArticleOutcome status = mmm_signature_get(&actor, &signature);
    if (status != ARTICLE_OK) {
        board_post_result(status, r);
        return NULL;
    }
    if (!signature.automatic) {
        return q->body;
    }
    size_t body = strlen(q->body), suffix = strlen(signature.body);
    if (body + suffix > ln_limit("BODY", BOARD_BODY)) {
        board_post_result(ARTICLE_BODY_LIMIT, r);
        return NULL;
    }
    memcpy(r->draft_body, q->body, body);
    memcpy(r->draft_body + body, signature.body, suffix + 1);
    return r->draft_body;
}
