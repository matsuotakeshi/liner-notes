/* Exercise the worker-to-connector wire contract independently of admission and storage. */
#include "operation.h"
#include "link_repository.h"
#include <assert.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>
#include "link_adapter.inc"

static BoardRequest request;
static BoardResult reply;
static LinkOutcome outcome;
static LinkQuery expected_query;
static int created;
static unsigned calls;

static void check_actor(const LinkActor *actor, uint32_t board) {
    assert(actor->user == 17 && actor->epoch == 9);
    assert(actor->grants == request.board_grants && board == 7);
    calls++;
}

void link_repository_fail(void) {
    assert(0 && "valid page must fit in a connector response");
}

LinkOutcome link_core_scan(const LinkActor *actor, uint32_t board, LinkQuery query, uint32_t start,
                           LinkPage *out, char *body, size_t capacity) {
    check_actor(actor, board);
    assert(start == 13 && query == expected_query && capacity == sizeof(reply.draft_body));
    memset(out, 0, sizeof(*out));
    /* Check scratch cleanup even if a failing producer has already filled it. */
    memset(body, 'x', capacity);
    strcpy(body, "a\r\nb\r\n");
    out->body_size = strlen(body);
    out->items[0] = (LinkItem){13, 3, 5, UINT64_C(5000000000), LINK_LIVE, "who", "50%", "a", "b"};
    out->count = 1;
    if (query == LINK_BATCH) {
        out->items[1] = (LinkItem){14, 13, 0, 125, LINK_HIDDEN, "anon", "", "-", "-"};
        out->items[2] = (LinkItem){15, 0, 1, 126, LINK_WITHDRAWN, "name", "", "c", "d"};
        out->count = 3;
        out->end = 1;
    }
    return outcome;
}

LinkOutcome link_core_lookup(const LinkActor *actor, uint32_t board, const char *origin,
                             const char *key, LinkReference *out) {
    check_actor(actor, board);
    assert(!strcmp(origin, "origin") && !strcmp(key, "key"));
    *out = (LinkReference){42, 6};
    return outcome;
}

LinkOutcome link_core_apply(const LinkActor *actor, const LinkEvent *event, LinkApplied *out) {
    check_actor(actor, event->board);
    assert(event->kind == request.action && event->revision == 13 && event->parent == 4);
    assert(event->created == UINT64_C(5000000000));
    assert(!strcmp(event->origin, "origin") && !strcmp(event->key, "key"));
    assert(!strcmp(event->author, "writer") && !strcmp(event->title, "subject"));
    assert(!strcmp(event->body, "content"));
    *out = (LinkApplied){{51, 13}, created};
    return outcome;
}

static void check_response(char action, LinkOutcome result, const char *expected) {
    memset(&reply, 0, sizeof(reply));
    request.action = action;
    outcome = result;
    calls = 0;
    link_execute(&request, &reply);
    assert(calls == 1);
    assert(!strcmp(reply.text, expected));
    assert(reply.feedback.failed == (result != LINK_OK));
    assert(reply.revoked == (result == LINK_REVOKED));
    assert(reply.selected == (result == LINK_OK && created ? 51u : 0u));
    for (size_t i = 0; i < sizeof(reply.draft_body); i++) {
        assert(reply.draft_body[i] == 0);
    }
}

static void check_scans(void) {
    expected_query = LINK_SNAPSHOT;
    check_response('S', LINK_OK,
                   "LINK ITEM 13 3 5000000000 LIVE a b 5\r\n"
                   "AUTHOR who\r\nTITLE 50%\r\nBODY 6\r\na\r\nb\r\n");
    check_response('S', LINK_REVOKED, "ERR session revoked\r\n");
    expected_query = LINK_METADATA;
    check_response('M', LINK_OK,
                   "LINK ITEM 13 3 5000000000 LIVE a b 5\r\n"
                   "AUTHOR who\r\nTITLE 50%\r\nBODY 0\r\n");
    expected_query = LINK_BATCH;
    check_response('B', LINK_OK,
                   "LINK ITEM 13 3 5000000000 LIVE a b 5\r\n"
                   "AUTHOR who\r\nTITLE 50%\r\nBODY 0\r\n"
                   "LINK ITEM 14 13 125 HIDDEN - - 0\r\n"
                   "AUTHOR anon\r\nTITLE \r\nBODY 0\r\n"
                   "LINK ITEM 15 0 126 WITHDRAWN c d 1\r\n"
                   "AUTHOR name\r\nTITLE \r\nBODY 0\r\nLINK END\r\n");
    check_response('B', LINK_STORAGE, "ERR link storage; restart inspection required\r\n");
}

int main(void) {
    request.op = BOARD_LINK;
    request.user = 17;
    request.user_epoch = 9;
    request.board = 7;
    request.cursor = 13;
    request.number = 4;
    request.since = UINT64_C(5000000000);
    strcpy(request.link_origin, "origin");
    strcpy(request.link_article, "key");
    strcpy(request.username, "writer");
    strcpy(request.title, "subject");
    strcpy(request.body, "content");
    check_scans();
    check_response('L', LINK_OK, "LINK LOOKUP 42 6\r\n");
    check_response('L', LINK_DENIED, "ERR link denied\r\n");
    check_response('T', LINK_OK, "LINK APPLIED 51 13\r\n");
    created = 1;
    check_response('P', LINK_OK, "LINK APPLIED 51 13\r\n");
    check_response('C', LINK_CONFLICT, "ERR link checkpoint conflicts with immutable article\r\n");
    check_response('W', LINK_POST_UNCERTAIN,
                   "ERR storage uncertain; restart inspection required\r\n");
    check_response('?', LINK_ACTION, "ERR link action\r\n");
    puts("PASS: connector wire bytes, actor, scan cleanup, lookup, apply and rejection");
    return 0;
}
