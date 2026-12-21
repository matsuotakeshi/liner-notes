/* Run the real queues and thread lifecycles, replacing only the service callbacks.
 * Each trace has a single worker as its writer. Inspect it only after join. */
#define _POSIX_C_SOURCE 200809L
#include "board_worker.h"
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
static unsigned board_trace[PAIRS * 2], vault_trace[PAIRS * 2];

int board_worker_running(void) {
    return 1;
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
        assert(check(context));
    }
}

void vault_bridge_execute(IdentityProvider identity, uint32_t user, uint32_t epoch, int operation,
                          uint32_t id, const char *argument, BoardResult *response) {
    (void)operation;
    (void)argument;
    (void)response;
    Principal principal;
    assert(user == 1 && epoch == 3);
    assert(identity.resolve(identity.context, user, epoch, &principal));
    assert(!strcmp(principal.subject, "legacy-member:1"));
    assert(vault_count < PAIRS * 2);
    vault_trace[vault_count++] = id;
}

void vault_bridge_transfer(IdentityProvider identity, uint32_t user, uint32_t epoch,
                           const char *line, unsigned protocol, BoardResult *response) {
    (void)identity;
    (void)user;
    (void)epoch;
    (void)line;
    (void)protocol;
    (void)response;
    abort();
}

void vault_bridge_binary(IdentityProvider identity, const BoardRequest *input,
                         BoardResult *response) {
    (void)identity;
    (void)input;
    (void)response;
    abort();
}

/* Stopping the vault revokes pending work. Consume the replies before stop. */
static void collect_replies(void) {
    static BoardResult result;
    unsigned retries = 0;
    for (unsigned i = 0; i < PAIRS * 2; i++) {
        while (!vault_worker_poll(&result)) {
            assert(++retries < 10000);
#ifdef _WIN32
            Sleep(1);
#else
            struct timespec delay = {.tv_nsec = 1000000};
            nanosleep(&delay, NULL);
#endif
        }
        assert(result.session == 7 && !result.revoked && !result.feedback.failed);
    }
}

int main(void) {
    static BoardRequest request;
    Principal principal = {.subject = "legacy-member:1"};
    request.user = 1;
    request.user_epoch = 3;
    request.session = 7;
    request.op = 'Y';
    assert(vault_worker_start());
    assert(board_worker_start());
    vault_worker_session(0, request.session, 1);
    for (unsigned i = 0; i < PAIRS; i++) {
        request.number = i * 2 + 1;
        assert(board_submit(&request));
        assert(vault_worker_submit(&request, &principal, NULL));
        request.number++;
        assert(board_save_disconnect(&request));
        assert(vault_worker_submit(&request, &principal, NULL));
    }
    board_worker_join();
    collect_replies();
    vault_worker_stop();
    assert(board_count == PAIRS * 2 && vault_count == PAIRS * 2);
    for (unsigned i = 0; i < PAIRS * 2; i++) {
        assert(board_trace[i] == i + 1 && vault_trace[i] == i + 1);
    }
    puts("PASS: board work, disconnect saves and vault work drain in ticket order");
    return 0;
}
