/* The same worker helper supplies article posts and outgoing mail. */
#include "board_request.h"
#include "mmm_notes.h"
#include "runtime_limits.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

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

int main(void) {
    post_rejections();
    signature_selection();
    signature_boundary();
    puts("PASS: signature opt-in, actor, lookup failures, exact limit and one byte over");
    return 0;
}
