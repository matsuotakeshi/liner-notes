/* Freeze worker dispatch so queue occupancy is deterministic. No I/O. */
#define _POSIX_C_SOURCE 200809L
#include "vault_worker.c"
#include <assert.h>

int main(void) {
    static BoardRequest request;
    static Principal principal;
    static BoardResult result;
    running = healthy = 1;
    request.user = request.user_epoch = 1;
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
    return 0;
}
