/* Freeze worker dispatch so queue occupancy is deterministic. No I/O. */
#define _POSIX_C_SOURCE 200809L
#include "vault_worker.c"
#include <assert.h>

int main(void) {
    static BoardRequest request;
    static Principal principal;
    static BoardResult result;
#ifdef _WIN32
    InitializeCriticalSection(&mutex);
    InitializeConditionVariable(&condition);
#endif
    running = healthy = 1;
    request.user = request.user_epoch = 1;
    request.op = 'Y';
    request.action = VAULT_CMD_BOARDSIGOP;
    request.session = 1;
    vault_worker_session(0, 1, 1);
    strcpy(request.body, "archive|legacy-member:3");
    strcpy(principal.subject, "legacy-member:1");
    assert(vault_worker_submit(&request, &principal));
    memset(request.body, 0, sizeof(request.body));
    memset(principal.subject, 0, sizeof(principal.subject));
    assert(jobs[0].state == 1 && !strcmp(jobs[0].request.body, "archive|legacy-member:3"));
    assert(!strcmp(jobs[0].principal.subject, "legacy-member:1"));
    jobs[0].state = 3;
    assert(vault_worker_poll(&result));
    assert(!jobs[0].state && !jobs[0].request.body[0] && !jobs[0].principal.subject[0]);
    request.action = 0;
    request.op = '$';
    for (int i = 0; i < ZMODEM_MAX; i++) {
        request.slot = i;
        request.session = request.zcontrol = i + 1;
        vault_worker_session(i, request.session, 1);
        assert(vault_worker_submit(&request, &principal));
    }
    assert(!vault_worker_submit(&request, &principal));
    request.zcontrol = 0;
    for (int i = 0; i < 16; i++) {
        request.slot = ZMODEM_MAX + i;
        request.session = request.slot + 1;
        vault_worker_session(request.slot, request.session, 1);
        assert(vault_worker_submit(&request, &principal));
    }
    assert(!vault_worker_submit(&request, &principal));
    jobs[JOBS - 1].state = 3;
    assert(vault_worker_poll(&result));
    assert(!vault_worker_submit(&request, &principal));
    request.zcontrol = request.session;
    assert(vault_worker_submit(&request, &principal));
#ifdef _WIN32
    DeleteCriticalSection(&mutex);
#endif
    puts("PASS: vault queue owns resolved arguments and preserves transfer capacity");
    return 0;
}
