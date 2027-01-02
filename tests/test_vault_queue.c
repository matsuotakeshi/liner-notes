/* Freeze worker dispatch so queue occupancy is deterministic. No I/O. */
#define _POSIX_C_SOURCE 200809L
#include "vault_worker.c"
#include <assert.h>
#include <stdlib.h>

/* No worker thread runs here. Keep the queue test linkable without section
 * garbage collection, and fail if it ever enters the I/O path. */
void board_completion_notify(void) {
    abort();
}

void vault_bridge_guard(int (*guard_fn)(void *), void *context) {
    (void)guard_fn;
    (void)context;
    abort();
}

void vault_bridge_execute(IdentityProvider identity, uint32_t user, uint32_t epoch, int operation,
                          uint32_t id, const char *argument, BoardResult *response) {
    (void)identity;
    (void)user;
    (void)epoch;
    (void)operation;
    (void)id;
    (void)argument;
    (void)response;
    abort();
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

/* Rejected work must not consume a ticket. A valid submission attempt
 * advances the known account epoch even if the connection has gone away. */
static void check_admission(void) {
    static BoardRequest request;
    static BoardResult result;
    Principal principal = {.subject = "legacy-member:2"};
    request.user = 2;
    request.user_epoch = 5;
    request.op = 'Y';
    request.action = VAULT_CMD_PASSWORD;
    request.session = 7;
    strcpy(request.body, "test-only");
    uint64_t first = next_ticket;
    assert(!vault_worker_submit(&request, &principal, "unexpected"));
    assert(!epochs[2]);
    assert(!vault_worker_submit(&request, &principal, NULL));
    assert(epochs[2] == 5);
    assert(jobs[0].state == JOB_FREE && !jobs[0].request.body[0]);
    assert(!jobs[0].principal.subject[0]);
    assert(!strcmp(request.body, "test-only"));
    vault_worker_session(0, 6, 1);
    assert(!vault_worker_submit(&request, &principal, NULL));
    vault_worker_session(0, 7, 1);
    vault_worker_session(0, 6, 0);
    vault_worker_account(2, 4);
    request.user_epoch = 4;
    assert(!vault_worker_submit(&request, &principal, NULL));
    request.user_epoch = 5;
    vault_worker_health(0);
    assert(!vault_worker_submit(&request, &principal, NULL));
    assert(jobs[0].state == JOB_FREE && !jobs[0].request.body[0]);
    request.zcontrol = 1;
    assert(!vault_worker_submit(&request, &principal, NULL));
    assert(!jobs[ORDINARY_JOBS].request.body[0] && !jobs[ORDINARY_JOBS].principal.subject[0]);
    request.zcontrol = 0;
    vault_worker_health(1);
    result.slot = -1;
    assert(next_ticket == first && !vault_worker_poll(&result));
    assert(result.slot == -1);
    vault_worker_session(-1, 8, 1);
    vault_worker_session(CONNECTION_MAX, 8, 1);
    assert(sessions[0].active && sessions[0].id == 7);
    assert(vault_worker_submit(&request, &principal, NULL));
    assert(jobs[0].state == JOB_PENDING && jobs[0].ticket == first);
    assert(!strcmp(jobs[0].request.body, request.body));
    vault_worker_account(2, 6);
    assert(!guard(&jobs[0]));
    jobs[0].state = JOB_READY;
    assert(vault_worker_poll(&result));
    assert(jobs[0].state == JOB_FREE && !jobs[0].request.body[0]);
    vault_worker_session(0, 7, 0);
}

static void check_resolved_arguments(BoardRequest *request, Principal *principal,
                                     BoardResult *result) {
    request->user = request->user_epoch = 1;
    request->op = 'Y';
    request->action = VAULT_CMD_BOARDSIGOP;
    request->session = 1;
    vault_worker_session(0, 1, 1);
    char target[] = "archive|legacy-member:3";
    strcpy(request->body, "supplied");
    strcpy(principal->subject, "legacy-member:1");
    assert(!vault_worker_submit(request, principal, NULL));
    assert(vault_worker_submit(request, principal, target));
    assert(!strcmp(request->body, "supplied"));
    memset(target, 0, sizeof(target));
    memset(request->body, 0, sizeof(request->body));
    memset(principal->subject, 0, sizeof(principal->subject));
    assert(jobs[0].state == 1 && !strcmp(jobs[0].request.body, "archive|legacy-member:3"));
    assert(!strcmp(jobs[0].principal.subject, "legacy-member:1"));
    jobs[0].state = 3;
    assert(vault_worker_poll(result));
    assert(!jobs[0].state && !jobs[0].request.body[0] && !jobs[0].principal.subject[0]);
    request->action = VAULT_CMD_OWNER;
    static char oversized[sizeof(request->body) + 1];
    memset(oversized, 'x', sizeof(request->body));
    assert(!vault_worker_submit(request, principal, oversized));
    assert(!jobs[0].state);
    assert(!vault_worker_submit(request, principal, NULL));
    assert(vault_worker_submit(request, principal, "legacy-member:3"));
    assert(!strcmp(jobs[0].request.body, "legacy-member:3"));
    jobs[0].state = 3;
    assert(vault_worker_poll(result));
}

static void fill_transfer_and_ordinary_slots(BoardRequest *request, const Principal *principal) {
    request->action = 0;
    request->op = '$';
    strcpy(request->body, "transfer");
    assert(!vault_worker_submit(request, principal, "unused"));
    for (int i = 0; i < ZMODEM_MAX; i++) {
        request->slot = i;
        request->session = request->zcontrol = i + 1;
        vault_worker_session(i, request->session, 1);
        assert(vault_worker_submit(request, principal, NULL));
    }
    assert(!vault_worker_submit(request, principal, NULL));
    assert(!strcmp(jobs[ORDINARY_JOBS].request.body, "transfer"));
    request->zcontrol = 0;
    for (int i = 0; i < 16; i++) {
        request->slot = ZMODEM_MAX + i;
        request->session = request->slot + 1;
        vault_worker_session(request->slot, request->session, 1);
        assert(vault_worker_submit(request, principal, NULL));
    }
    assert(!vault_worker_submit(request, principal, NULL));
}

static void check_revocation_at_capacity(BoardRequest *request, const Principal *principal,
                                         BoardResult *result) {
    /* Queue saturation does not delay a newer account epoch. */
    request->user_epoch = 2;
    uint64_t ticket = next_ticket;
    assert(!vault_worker_submit(request, principal, NULL));
    assert(next_ticket == ticket && !guard(&jobs[0]));
    jobs[JOBS - 1].state = 3;
    assert(vault_worker_poll(result));
    assert(!vault_worker_submit(request, principal, NULL));
    request->zcontrol = request->session;
    assert(vault_worker_submit(request, principal, NULL));
    /* Stop revokes an already admitted request and blocks the next one
     * even if a dedicated slot is available and the session is current. */
    assert(valid_locked(&jobs[JOBS - 1].request));
    ending = 1;
    assert(!valid_locked(&jobs[JOBS - 1].request));
    jobs[JOBS - 1].state = JOB_FREE;
    assert(!vault_worker_submit(request, principal, NULL));
}

int main(void) {
    static BoardRequest request;
    static Principal principal;
    static BoardResult result;
#ifdef _WIN32
    InitializeCriticalSection(&worker.mutex);
    InitializeConditionVariable(&worker.condition);
#endif
    running = healthy = 1;
    check_admission();
    check_resolved_arguments(&request, &principal, &result);
    fill_transfer_and_ordinary_slots(&request, &principal);
    check_revocation_at_capacity(&request, &principal, &result);
#ifdef _WIN32
    DeleteCriticalSection(&worker.mutex);
#endif
    puts("PASS: vault queue owns resolved arguments and preserves transfer capacity");
    return 0;
}
