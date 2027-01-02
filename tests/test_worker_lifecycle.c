/* Run the real queues and thread lifecycles, replacing only the service callbacks.
 * Each trace has a single worker as its writer. Inspect it only after join. */
#define _POSIX_C_SOURCE 200809L
#include "board_worker.h"
#include "board_conference.h"
#include "vault_worker.h"
#include "vault_bridge.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

enum { PAIRS = 8 };
static unsigned board_count, vault_count;
static unsigned checks, releases;
static unsigned board_trace[PAIRS * 2], vault_trace[PAIRS * 2];

static int accepting;

int board_worker_running(void) {
    return accepting;
}

void board_completion_notify(void) {
}

void board_process_disconnect(const BoardRequest *request) {
    assert(board_count < PAIRS * 2);
    assert(request->user == 1 && request->number % 2 == 0);
    board_trace[board_count++] = request->number;
}

void board_process_job(BoardRequest *request, BoardResult *result) {
    assert(board_count < PAIRS * 2);
    assert(request->number % 2 == 1);
    board_trace[board_count++] = request->number;
    result->deferred = 0;
}

void vault_bridge_guard(int (*check)(void *), void *context) {
    if (check) {
        assert(checks == releases && check(context));
        checks++;
    } else {
        assert(context == NULL && checks == releases + 1);
        releases++;
    }
}

void vault_bridge_execute(IdentityProvider identity, uint32_t user, uint32_t epoch, int operation,
                          uint32_t id, const char *argument, BoardResult *response) {
    Principal principal;
    assert(user == 1 && epoch == 3);
    assert(identity.resolve(identity.context, user, epoch, &principal));
    assert(!strcmp(principal.subject, "legacy-member:1"));
    assert(checks == releases + 1);
    assert(!identity.resolve(identity.context, user, epoch + 1, &principal));
    if (operation != 0) {
        assert(operation == VAULT_CMD_INFO || operation == VAULT_CMD_DESCRIPTION ||
               operation == VAULT_CMD_BOARDSET || operation == VAULT_CMD_OWNER);
        snprintf(response->text, sizeof(response->text), "[%s]", argument);
        return;
    }
    assert(vault_count < PAIRS * 2);
    vault_trace[vault_count++] = id;
}

void vault_bridge_transfer(IdentityProvider identity, uint32_t user, uint32_t epoch,
                           const char *line, unsigned protocol, BoardResult *response) {
    Principal principal;
    assert(identity.resolve(identity.context, user, epoch, &principal));
    assert(checks == releases + 1 && !strcmp(line, "transfer"));
    assert(protocol == (response->zcontrol ? 5u : 0u));
    strcpy(response->text, "line");
}

void vault_bridge_binary(IdentityProvider identity, const BoardRequest *input,
                         BoardResult *response) {
    Principal principal;
    assert(checks == releases + 1 && input->op == '^');
    assert(identity.resolve(identity.context, input->user, input->user_epoch, &principal));
    response->feedback.file_detail = 1;
    response->content.id = 123;
    response->page.kind = OPERATION_PAGE_FILES;
    strcpy(response->draft_title, "guide");
    strcpy(response->draft_body, "partial");
    strcpy(response->text, "binary payload longer than the revocation notice");
    response->binary_size = 7;
    /* Invalidate this identity during I/O, before publication. */
    if (input->zcontrol) {
        vault_worker_account(input->user, input->user_epoch + 1);
    } else {
        vault_worker_session(input->slot, input->session + 1, 1);
        vault_worker_session(input->slot, input->session, 0);
    }
    assert(!identity.resolve(identity.context, input->user, input->user_epoch, &principal));
}

/* Stopping the vault revokes pending work. Consume the replies before stop. */
static const BoardResult *next_reply(void) {
    static BoardResult result;
    unsigned retries = 0;
    while (!vault_worker_poll(&result)) {
        assert(++retries < 10000);
#ifdef _WIN32
        Sleep(1);
#else
        struct timespec delay = {.tv_nsec = 1000000};
        nanosleep(&delay, NULL);
#endif
    }
    assert(result.session == 7 && result.slot == 0 && result.sigop == -1);
    return &result;
}

static void expect_reply(BoardRequest *q, Principal *p, const char *target, const char *text) {
    assert(vault_worker_submit(q, p, target));
    const BoardResult *r = next_reply();
    assert(!r->revoked && !r->feedback.failed && r->structured == q->structured);
    assert(r->zcontrol == q->zcontrol && !strcmp(r->text, text));
}

static void expect_revocation(BoardRequest *q, Principal *p) {
    assert(vault_worker_submit(q, p, NULL));
    const BoardResult *r = next_reply();
    assert(r->revoked && r->feedback.failed && !r->feedback.file_detail && !r->content.id);
    assert(r->page.kind == OPERATION_PAGE_NONE && !r->draft_body[0] && !r->binary_size);
    assert(!strcmp(r->text, "ERR session revoked\r\n"));
    assert(r->structured == q->structured && r->zcontrol == q->zcontrol);
    assert(!r->draft_title[0] && !r->text[sizeof("ERR session revoked\r\n")]);
    assert(!vault_worker_submit(q, p, NULL));
}

static void check_dispatch(BoardRequest *q, Principal *p) {
    q->structured = 1;
    strcpy(q->title, "title");
    q->action = VAULT_CMD_INFO;
    expect_reply(q, p, NULL, "[title]");
    q->action = VAULT_CMD_DESCRIPTION;
    expect_reply(q, p, NULL, "[]");
    q->action = VAULT_CMD_BOARDSET;
    expect_reply(q, p, NULL, "[]");
    q->action = VAULT_CMD_OWNER;
    expect_reply(q, p, "owner", "[owner]");
    strcpy(q->body, "transfer");
    q->action = VAULT_CMD_INFO;
    expect_reply(q, p, NULL, "[transfer]");
    q->op = 'T';
    q->scope = 5;
    expect_reply(q, p, NULL, "line");
    q->zcontrol = 1;
    expect_reply(q, p, NULL, "line");
    q->op = '^';
    expect_revocation(q, p);
    q->user_epoch++;
    q->zcontrol = 0;
    expect_revocation(q, p);
}

static void check_idle_queue(BoardRequest *request, BoardResult *result) {
    ConferenceActor actor = {request->session, request->slot, request->user, request->user_epoch};
    board_conference_session(actor.slot, actor.session, actor.user, actor.epoch);
    assert(board_conference_current(&actor));
    board_conference_session(actor.slot, actor.session, actor.user, actor.epoch + 1);
    assert(!board_conference_current(&actor));
    actor.epoch++;
    assert(board_conference_current(&actor));
    board_conference_session(actor.slot, 0, 0, 0);
    assert(!board_conference_current(&actor));
    request->user = 0;
    assert(board_save_disconnect(request));
    request->user = actor.user;
    assert(!board_poll(result) && result->session == 42);
}

/* A separate process covers an immediate stop without assuming either
 * consumer has reached its first wait or supporting in-process restart. */
static void stop_idle_workers(void) {
    static BoardRequest request;
    static BoardResult result;
    Principal principal = {.subject = "legacy-member:1"};
    request.user = request.user_epoch = 1;
    request.session = 7;
    result.session = 42;
    assert(!board_submit(&request));
    assert(board_save_disconnect(&request));
    assert(!board_poll(&result) && result.session == 42);
    assert(board_worker_start());
    assert(vault_worker_start());
    accepting = 1;
    vault_worker_session(0, request.session, 1);
    board_worker_join();
    vault_worker_stop();
    accepting = 0;
    assert(!board_submit(&request));
    assert(board_save_disconnect(&request));
    assert(!board_poll(&result) && result.session == 42);
    assert(!board_count && !vault_count && !checks && !releases);
    assert(!vault_worker_poll(&result));
    assert(!vault_worker_submit(&request, &principal, NULL));
    vault_worker_stop();
    puts("PASS: idle board and vault stop without jobs or further vault access");
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "idle")) {
        stop_idle_workers();
        return 0;
    }
    assert(argc == 1);
    static BoardRequest request;
    Principal principal = {.subject = "legacy-member:1"};
    request.user = 1;
    request.user_epoch = 3;
    request.session = 7;
    request.op = 'Y';
    assert(vault_worker_start());
    assert(board_worker_start());
    accepting = 1;
    vault_worker_session(0, request.session, 1);
    static BoardResult result;
    result.session = 42;
    check_idle_queue(&request, &result);
    for (unsigned i = 0; i < PAIRS; i++) {
        request.number = i * 2 + 1;
        assert(board_submit(&request));
        assert(vault_worker_submit(&request, &principal, NULL));
        request.number++;
        assert(board_save_disconnect(&request));
        assert(vault_worker_submit(&request, &principal, NULL));
    }
    board_worker_join();
    for (unsigned i = 0; i < PAIRS * 2; i++) {
        const BoardResult *r = next_reply();
        assert(!r->revoked && !r->feedback.failed);
    }
    check_dispatch(&request, &principal);
    vault_worker_stop();
    assert(checks == PAIRS * 2 + 9 && releases == checks);
    assert(board_count == PAIRS * 2 && vault_count == PAIRS * 2);
    for (unsigned i = 0; i < PAIRS * 2; i++) {
        assert(board_trace[i] == i + 1 && vault_trace[i] == i + 1);
    }
    puts("PASS: board work, disconnect saves and vault work drain in ticket order");
    return 0;
}
