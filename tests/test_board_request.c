/* The same worker helper supplies article posts and outgoing mail. */
#define _POSIX_C_SOURCE 200809L
#include "board_request.h"
#include "mmm_notes.h"
#include "runtime_limits.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Capture the existing Z action numbers independently of the adapter names. */
static void extended_action_numbers(void) {
    assert(EXTRA_WITHDRAW == 1 && EXTRA_RETITLE == 2);
    assert(EXTRA_FIND == 3 && EXTRA_SCAN == 4 && EXTRA_DIRECT == 5);
    assert(EXTRA_BOARD_INFO == 6 && EXTRA_PROFILE == 7);
    assert(EXTRA_HANDLE == 8 && EXTRA_BIO == 9 && EXTRA_PROFILES == 10);
    assert(EXTRA_NEWS == 11 && EXTRA_LOCATION == 12 && EXTRA_OCCUPATION == 13);
    assert(EXTRA_INTERESTS == 14 && EXTRA_WEBSITE == 15 && EXTRA_CONTACT == 16);
    assert(EXTRA_AUTHOR_PROFILE == 17);
}

static BoardRequest request;
static BoardResult result;
static unsigned lookups;
static ArticleOutcome outcome;
static MmmSignature signature;

ArticleOutcome mmm_signature_get(const ArticleActor *actor, MmmSignature *out) {
    assert(actor->user == request.user && actor->epoch == request.user_epoch);
    assert(actor->board_grants == request.board_grants);
    lookups++;
    *out = signature;
    return outcome;
}

/* Posting looks up a parent, not the target of a read or moderation request. */
static void post_rejections(void) {
    static const struct {
        ArticleOutcome status;
        const char *message;
    } cases[] = {
        {ARTICLE_NOT_FOUND, "ERR no parent\r\n"},
        {ARTICLE_INVALID_QUERY, "ERR command\r\n"},
        {ARTICLE_REVOKED, "ERR session revoked\r\n"},
        {ARTICLE_MEMBER_STORAGE, "ERR member storage unavailable\r\n"},
        {ARTICLE_MODERATION_STORAGE, "ERR moderation storage unavailable\r\n"},
        {ARTICLE_POLICY_STORAGE, "ERR board policy storage\r\n"},
        {ARTICLE_EXTRAS_STORAGE, "ERR extras storage\r\n"},
        {ARTICLE_BOARD_DENIED, "ERR board unavailable\r\n"},
        {ARTICLE_POST_UNCERTAIN, "ERR storage uncertain; restart inspection required\r\n"},
        {ARTICLE_MODERATION_WRITE, "ERR article storage\r\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        memset(&result, 0, sizeof(result));
        board_post_result(cases[i].status, &result);
        assert(result.feedback.failed && !strcmp(result.text, cases[i].message));
        assert(result.revoked == (cases[i].status == ARTICLE_REVOKED));
    }
    memset(&result, 0, sizeof(result));
}

static void check_target(BoardArticleTarget target, ArticleOutcome status, const char *message) {
    memset(&result, 0, sizeof(result));
    result.service_number = 19;
    board_article_failure(&result, target, status);
    assert(result.feedback.failed && !strcmp(result.text, message));
    assert(result.revoked == (status == ARTICLE_REVOKED));
    assert(result.service_number == 19 && !result.selected && !result.feedback.article_access);
}

static void target_rejections(void) {
    static const BoardArticleTarget targets[] = {BOARD_TARGET_READ, BOARD_TARGET_MODERATION,
                                                 BOARD_TARGET_EDIT};
    for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); i++) {
        check_target(targets[i], ARTICLE_NOT_FOUND, "ERR no article\r\n");
        check_target(targets[i], ARTICLE_REVOKED, "ERR session revoked\r\n");
        check_target(targets[i], ARTICLE_ADMIN_REQUIRED, "ERR admin required\r\n");
        check_target(targets[i], ARTICLE_MODERATION_STORAGE,
                     "ERR moderation storage unavailable\r\n");
        check_target(targets[i], ARTICLE_POLICY_STORAGE, "ERR board policy storage\r\n");
        check_target(targets[i], ARTICLE_MEMBER_STORAGE, "ERR member storage unavailable\r\n");
        check_target(targets[i], ARTICLE_EXTRAS_STORAGE, "ERR extras storage\r\n");
    }
    check_target(BOARD_TARGET_READ, ARTICLE_SETTINGS_STORAGE, "ERR article storage\r\n");
    check_target(BOARD_TARGET_MODERATION, ARTICLE_SETTINGS_STORAGE,
                 "ERR moderation storage uncertain\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_SETTINGS_STORAGE, "ERR settings storage\r\n");
    check_target(BOARD_TARGET_READ, ARTICLE_BOARD_DENIED, "ERR article storage\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_BOARD_DENIED, "ERR board unavailable\r\n");
    check_target(BOARD_TARGET_READ, ARTICLE_LOGIN_REQUIRED, "ERR article storage\r\n");
    check_target(BOARD_TARGET_READ, ARTICLE_WITHDRAWN_TARGET, "ERR article storage\r\n");
    check_target(BOARD_TARGET_MODERATION, ARTICLE_LOGIN_REQUIRED, "ERR login required\r\n");
    check_target(BOARD_TARGET_MODERATION, ARTICLE_WITHDRAWN_TARGET, "ERR article withdrawn\r\n");
    check_target(BOARD_TARGET_MODERATION, ARTICLE_STORAGE, "ERR moderation storage uncertain\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_STORAGE, "ERR article storage\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_WITHDRAWN_TARGET, "ERR article withdrawn\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_IMPORTED,
                 "ERR imported article; use HIDE for local moderation\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_LINK_STORAGE,
                 "ERR link storage; restart inspection required\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_INVALID_QUERY, "ERR search query\r\n");
    check_target(BOARD_TARGET_EDIT, ARTICLE_OWNER_REQUIRED, "ERR article owner\r\n");
    memset(&result, 0, sizeof(result));
    puts("PASS: distinct read, moderation, edit and post errors preserve revocation and effects");
}

static void rejected_member(void) {
    memset(&result, 0, sizeof(result));
    result.feedback.charset_reply = 1;
    strcpy(result.text, "unchanged");
    assert(!board_member_failed(MEMBER_CORE_OK, &result));
    assert(!result.feedback.failed && !result.revoked && result.feedback.charset_reply);
    assert(!strcmp(result.text, "unchanged"));
    assert(board_member_failed(MEMBER_CORE_REVOKED, &result));
    assert(result.revoked && result.feedback.failed && result.feedback.charset_reply);
    assert(!strcmp(result.text, "ERR session revoked\r\n"));
    memset(&result, 0, sizeof(result));
    assert(board_member_failed(MEMBER_CORE_LOGIN_REQUIRED, &result));
    assert(!result.revoked && result.feedback.failed);
    assert(!strcmp(result.text, "ERR login required\r\n"));
    memset(&result, 0, sizeof(result));
}

static void mail_notification(void) {
    memset(&result, 0, sizeof(result));
    result.mail_revision = 37;
    result.mail_notice = 3;
    result.mail_draft_notice = 1;
    board_publish_mail_notify(&result,
                              (MemberMailNotify){.user = 7, .revision = UINT32_MAX, .deny = 1});
    assert(result.mail_notify_user == 7 && result.mail_notify_deny);
    assert(result.mail_notify_revision == UINT32_MAX);
    board_publish_mail_notify(&result, (MemberMailNotify){.user = 9});
    assert(result.mail_notify_user == 9 && !result.mail_notify_deny &&
           !result.mail_notify_revision);
    assert(result.mail_revision == 37 && result.mail_notice == 3 && result.mail_draft_notice);
    assert(!result.feedback.failed && !result.auth && !result.text[0]);
    memset(&result, 0, sizeof(result));
}

static void signature_selection(void) {
    request.user = 71;
    request.user_epoch = 43;
    strcpy(signature.body, "-- test\r\n");
    strcpy(request.body, "message\r\n");
    assert(board_signed_body(&request, &result) == request.body && !lookups);
    request.append_signature = 1;
    assert(board_signed_body(&request, &result) == request.body && lookups == 1);
    signature.automatic = 1;
    request.body[0] = 0;
    assert(board_signed_body(&request, &result) == request.body && lookups == 1);
    assert(!result.feedback.failed && !result.draft_body[0]);

    strcpy(request.body, "message\r\n");
    outcome = ARTICLE_REVOKED;
    assert(!board_signed_body(&request, &result) && lookups == 2);
    assert(result.feedback.failed && result.revoked && !result.draft_body[0]);
    assert(!strcmp(result.text, "ERR session revoked\r\n"));
    memset(&result, 0, sizeof(result));
    outcome = ARTICLE_SETTINGS_STORAGE;
    assert(!board_signed_body(&request, &result) && lookups == 3);
    assert(result.feedback.failed && !result.revoked && !result.draft_body[0]);
    assert(!strcmp(result.text, "ERR settings storage\r\n"));
}

static void signature_boundary(void) {
    memset(&request, 0, sizeof(request));
    request.user = 17;
    request.user_epoch = 9;
    request.append_signature = 1;
    signature.automatic = 1;
    strcpy(signature.body, "-- test\r\n");
    memset(&result, 0, sizeof(result));
    outcome = ARTICLE_OK;
    size_t limit = (size_t)ln_limit("BODY", BOARD_BODY);
    size_t suffix = strlen(signature.body);
    assert(limit > suffix);
    size_t length = limit - suffix;
    memset(request.body, 'a', length);
    request.body[length] = 0;
    const char *body = board_signed_body(&request, &result);
    assert(body == result.draft_body && !result.feedback.failed);
    assert(strlen(body) == limit && !memcmp(body, request.body, length));
    assert(!strcmp(body + length, signature.body) && !request.body[length]);

    memset(&result, 0, sizeof(result));
    request.body[length] = 'b';
    request.body[length + 1] = 0;
    assert(!board_signed_body(&request, &result));
    assert(result.feedback.failed && !result.draft_body[0]);
    assert(!strcmp(result.text, "ERR body limit\r\n"));
    assert(request.body[length] == 'b' && !request.body[length + 1]);
}

/* Even a last page has a result. Preserve unrelated operation effects. */
static void listing_feedback(void) {
    memset(&result, 0, sizeof(result));
    result.feedback.seen = 1;
    strcpy(result.text, "ROWS\r\n");
    board_end_listing(&result, strlen(result.text), UINT32_MAX);
    assert(result.feedback.page_found && result.feedback.page_next == UINT32_MAX);
    assert(result.feedback.seen && !result.feedback.failed);
    assert(!strcmp(result.text, "ROWS\r\nEND NEXT 4294967295\r\n"));

    board_end_listing(&result, 0, 0);
    assert(result.feedback.page_found && !result.feedback.page_next);
    assert(result.feedback.seen && !strcmp(result.text, "END NEXT 0\r\n"));
}

int main(void) {
    extended_action_numbers();
    post_rejections();
    target_rejections();
    rejected_member();
    mail_notification();
    signature_selection();
    signature_boundary();
    listing_feedback();
    puts("PASS: signature opt-in, actor, lookup failures, exact limit and one byte over");
    return 0;
}
