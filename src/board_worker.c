#define _POSIX_C_SOURCE 200809L
#include "board_worker.h"
#include "app_limits.h"
#include "board.h"
#include "board_conference.h"
#include "vault_worker.h"
#include <stdlib.h>
#include <string.h>
#include "worker_thread.h"

static WorkerThread worker = WORKER_THREAD_INITIALIZER;

#define QUEUE 32
static int ending;
static ConferenceActor conference_sessions[CONNECTION_MAX];

typedef struct UiSave {
    struct UiSave *next;
    uint64_t ticket;
    BoardRequest request;
} UiSave;
static UiSave *ui_head;
static UiSave *ui_tail;
typedef enum { JOB_FREE, JOB_PENDING, JOB_RUNNING, JOB_READY } BoardJobState;
static struct {
    BoardJobState state;
    uint64_t ticket;
    BoardRequest request;
    BoardResult result;
} jobs[QUEUE];
/* Both queues share a ticket sequence. Only the worker consumes tickets. */
static uint64_t next_ticket;

void board_conference_session(int slot, unsigned long session, uint32_t user, uint32_t epoch) {
    if (!board_worker_running() || slot < 0 || slot >= CONNECTION_MAX) {
        return;
    }
    worker_lock(&worker);
    conference_sessions[slot] = (ConferenceActor){session, slot, user, epoch};
    worker_unlock(&worker);
}

int board_conference_current(const ConferenceActor *actor) {
    if (actor->slot < 0 || actor->slot >= CONNECTION_MAX) {
        return 0;
    }
    worker_lock(&worker);
    ConferenceActor live = conference_sessions[actor->slot];
    worker_unlock(&worker);
    return live.session == actor->session && live.user == actor->user && live.epoch == actor->epoch;
}

static int oldest_pending_job(void) {
    int job = -1;
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_PENDING && (job < 0 || jobs[i].ticket < jobs[job].ticket)) {
            job = i;
        }
    }
    return job;
}

static UiSave *take_disconnect_save(int job) {
    if (!ui_head || (job >= 0 && ui_head->ticket >= jobs[job].ticket)) {
        return NULL;
    }
    UiSave *save = ui_head;
    ui_head = save->next;
    if (!ui_head) {
        ui_tail = NULL;
    }
    return save;
}

static void run_queue(void) {
    worker_lock(&worker);
    for (;;) {
        /* Select under the lock and drain both queues before stopping. */
        int job = oldest_pending_job();
        UiSave *save = take_disconnect_save(job);
        if (save) {
            worker_unlock(&worker);
            board_process_disconnect(&save->request);
            free(save);
            worker_lock(&worker);
            continue;
        }
        if (job < 0) {
            if (ending) {
                break;
            }
            worker_wait(&worker);
            continue;
        }
        jobs[job].state = JOB_RUNNING;
        worker_unlock(&worker);
        board_process_job(&jobs[job].request, &jobs[job].result);
        worker_lock(&worker);
        /* A deferred request completes through the vault worker. */
        jobs[job].state = jobs[job].result.deferred ? JOB_FREE : JOB_READY;
        if (jobs[job].state == JOB_READY) {
            board_completion_notify();
        }
    }
    worker_unlock(&worker);
}

int board_worker_start(void) {
    memset(conference_sessions, 0, sizeof(conference_sessions));
    return worker_start(&worker, run_queue);
}

void board_worker_join(void) {
    worker_lock(&worker);
    ending = 1;
    worker_wake(&worker);
    worker_unlock(&worker);
    worker_join(&worker);
}

int board_save_disconnect(const BoardRequest *q) {
    if (!board_worker_running() || !q->user) {
        return 1;
    }
    UiSave *save = calloc(1, sizeof(*save));
    if (!save) {
        return 0;
    }
    save->request = *q;
    worker_lock(&worker);
    save->ticket = next_ticket++;
    if (ui_tail) {
        ui_tail->next = save;
    } else {
        ui_head = save;
    }
    ui_tail = save;
    worker_wake(&worker);
    worker_unlock(&worker);
    return 1;
}

int board_submit(const BoardRequest *q) {
    if (!board_worker_running()) {
        return 0;
    }
    worker_lock(&worker);
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_FREE) {
            jobs[i].request = *q;
            jobs[i].state = JOB_PENDING;
            jobs[i].ticket = next_ticket++;
            worker_wake(&worker);
            worker_unlock(&worker);
            return 1;
        }
    }
    worker_unlock(&worker);
    return 0;
}

/* Result collection follows slot order, independently of execution order. */
int board_poll(BoardResult *r) {
    if (!board_worker_running()) {
        return 0;
    }
    worker_lock(&worker);
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_READY) {
            *r = jobs[i].result;
            jobs[i].state = JOB_FREE;
            worker_unlock(&worker);
            return 1;
        }
    }
    worker_unlock(&worker);
    return vault_worker_poll(r);
}
