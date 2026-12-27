/* Check the runtime side of the queue independently of the worker threads. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_queue.h"
#include "runtime_completion.h"
#include "session_io.h"
#include "board.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static RuntimePoll batch;
static RuntimeServices services;
static Session client;
static int wakeup, registered, requests, submissions, busy;
static unsigned pending, delivered, drains;
static int polling;
static BoardRequest *request;
static BoardResult *reply;
static SessionAccountEpochs *epochs;

static void check_erased(const void *data, size_t size) {
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i++) {
        assert(bytes[i] == 0);
    }
}

int board_completion_fd(void) {
    return wakeup;
}

int runtime_poll_wakeup(RuntimePoll *poll, int fd) {
    assert(poll == &batch && fd == wakeup);
    registered++;
    return fd != 17;
}

int session_transfer_helper_request(const Session *s, int generation, const char *line,
                                    BoardRequest *q) {
    assert(s == &client && generation == 19 && !strcmp(line, "control"));
    request = q;
    memset(q, 0x71, sizeof(*q));
    q->session = s->core.id;
    return ++requests != 1;
}

int board_submit(const BoardRequest *q) {
    assert(q == request && q->session == client.core.id);
    submissions++;
    return !busy;
}

void board_completion_drain(void) {
    assert(!polling);
    polling = 1;
    drains++;
}

int board_poll(BoardResult *result) {
    assert(polling);
    if (!pending) {
        polling = 0;
        return 0;
    }
    if (reply) {
        assert(reply == result && reply->session == delivered);
    }
    reply = result;
    memset(reply, 0x72, sizeof(*reply));
    reply->session = delivered + 1;
    pending--;
    return 1;
}

void runtime_complete_result(const RuntimeServices *s, SessionAccountEpochs *state,
                             BoardResult *result) {
    assert(s == &services && result == reply && polling);
    assert(!epochs || epochs == state);
    epochs = state;
    assert(state->latest[1] == delivered);
    delivered++;
    assert(result->session == delivered);
    state->latest[1] = delivered;
}

static void check_drain(unsigned count) {
    const unsigned before = delivered;
    const unsigned previous = drains;
    pending = count;
    reply = NULL;
    runtime_queue_drain(&services);
    assert(drains == previous + 1 && !pending && !polling);
    assert(delivered == before + count);
    if (count) {
        check_erased(reply, sizeof(*reply));
    }
}

int main(void) {
    wakeup = -1;
    assert(runtime_queue_watch(&batch));
    wakeup = 17;
    assert(!runtime_queue_watch(&batch));
    wakeup = 0;
    assert(runtime_queue_watch(&batch));
    assert(registered == 3 && !drains);
    check_drain(0);
    check_drain(5);

    client.core.id = 23;
    assert(runtime_queue_route(&client, 19, "control") == RUNTIME_ZMODEM_REJECTED);
    assert(!submissions);
    check_erased(request, sizeof(*request));
    busy = 1;
    assert(runtime_queue_route(&client, 19, "control") == RUNTIME_ZMODEM_BUSY);
    assert(submissions == 1);
    check_erased(request, sizeof(*request));
    check_drain(0);
    busy = 0;
    client.core.id = 24;
    assert(runtime_queue_route(&client, 19, "control") == RUNTIME_ZMODEM_QUEUED);
    assert(requests == 3 && submissions == 2);
    check_erased(request, sizeof(*request));
    check_drain(1);
    check_drain(3);
    puts("PASS: worker wakeup, ordered batches, account epochs and transfer retry ownership");
    return 0;
}
