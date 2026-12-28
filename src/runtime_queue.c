#define _POSIX_C_SOURCE 200809L
#include "runtime_queue.h"
#include "runtime_completion.h"
#include "board.h"
#include "session_io.h"
#include <openssl/crypto.h>

int runtime_queue_watch(RuntimePoll *batch) {
    return runtime_poll_wakeup(batch, board_completion_fd());
}

RuntimeZmodemRoute runtime_queue_route(const Session *session, int generation, const char *line) {
    /* The event loop routes one helper line at a time. Session rebuilds the
     * request on every retry. The worker queue copies it before returning. */
    static BoardRequest request;
    RuntimeZmodemRoute route = RUNTIME_ZMODEM_REJECTED;
    if (session_transfer_helper_request(session, generation, line, &request)) {
        route = board_submit(&request) ? RUNTIME_ZMODEM_QUEUED : RUNTIME_ZMODEM_BUSY;
    }
    OPENSSL_cleanse(&request, sizeof(request));
    return route;
}

/* Reuse one worker result. Committed effects survive requester disconnect and
 * must reach their recipients before the originating session sees the reply. */
void runtime_queue_drain(const RuntimeServices *services) {
    static SessionAccountEpochs account_epochs;
    /* The sole runtime thread drains replies synchronously and never re-enters
     * this pump. Keep the large reply off the stack alongside the epoch table.
     * Both workers overwrite the entire reply on each successful poll. */
    static BoardResult completion;
    board_completion_drain();
    if (!board_poll(&completion)) {
        return;
    }
    do {
        runtime_complete_result(services, &account_epochs, &completion);
    } while (board_poll(&completion));
    OPENSSL_cleanse(&completion, sizeof(completion));
}
