#define _POSIX_C_SOURCE 200809L
#include "board_worker.h"
#include "app_limits.h"
#include "board.h"
#include "board_conference.h"
#include "vault_worker.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
static CRITICAL_SECTION mutex;
static CONDITION_VARIABLE condition;
static HANDLE worker;
#define LOCK() EnterCriticalSection(&mutex)
#define UNLOCK() LeaveCriticalSection(&mutex)
#define WAKE() WakeConditionVariable(&condition)
#define WAIT() SleepConditionVariableCS(&condition, &mutex, INFINITE)
#else
#include <pthread.h>
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static pthread_t worker;
#define LOCK() pthread_mutex_lock(&mutex)
#define UNLOCK() pthread_mutex_unlock(&mutex)
#define WAKE() pthread_cond_signal(&condition)
#define WAIT() pthread_cond_wait(&condition, &mutex)
#endif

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
    LOCK();
    conference_sessions[slot] = (ConferenceActor){session, slot, user, epoch};
    UNLOCK();
}

int board_conference_current(const ConferenceActor *actor) {
    if (actor->slot < 0 || actor->slot >= CONNECTION_MAX) {
        return 0;
    }
    LOCK();
    ConferenceActor live = conference_sessions[actor->slot];
    UNLOCK();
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
    LOCK();
    for (;;) {
        /* Select under the lock and drain both queues before stopping. */
        int job = oldest_pending_job();
        UiSave *save = take_disconnect_save(job);
        if (save) {
            UNLOCK();
            board_process_disconnect(&save->request);
            free(save);
            LOCK();
            continue;
        }
        if (job < 0) {
            if (ending) {
                break;
            }
            WAIT();
            continue;
        }
        jobs[job].state = JOB_RUNNING;
        UNLOCK();
        board_process_job(&jobs[job].request, &jobs[job].result);
        LOCK();
        /* A deferred request completes through the vault worker. */
        jobs[job].state = jobs[job].result.deferred ? JOB_FREE : JOB_READY;
        if (jobs[job].state == JOB_READY) {
            board_completion_notify();
        }
    }
    UNLOCK();
}

/* Each platform requires its own thread entry signature. */
#ifdef _WIN32
static unsigned __stdcall work(void *unused) {
    (void)unused;
    run_queue();
    return 0;
}
#else
static void *work(void *unused) {
    (void)unused;
    run_queue();
    return NULL;
}
#endif

int board_worker_start(void) {
    memset(conference_sessions, 0, sizeof(conference_sessions));
#ifdef _WIN32
    InitializeCriticalSection(&mutex);
    InitializeConditionVariable(&condition);
    worker = (HANDLE)_beginthreadex(NULL, 32 * 1024 * 1024, work, NULL, 0, NULL);
    if (!worker) {
        DeleteCriticalSection(&mutex);
        return 0;
    }
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 32 * 1024 * 1024);
    int created = pthread_create(&worker, &attr, work, NULL);
    pthread_attr_destroy(&attr);
    if (created) {
        return 0;
    }
#endif
    return 1;
}

void board_worker_join(void) {
    LOCK();
    ending = 1;
    WAKE();
    UNLOCK();
#ifdef _WIN32
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
    DeleteCriticalSection(&mutex);
#else
    pthread_join(worker, NULL);
#endif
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
    LOCK();
    save->ticket = next_ticket++;
    if (ui_tail) {
        ui_tail->next = save;
    } else {
        ui_head = save;
    }
    ui_tail = save;
    WAKE();
    UNLOCK();
    return 1;
}

int board_submit(const BoardRequest *q) {
    if (!board_worker_running()) {
        return 0;
    }
    LOCK();
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_FREE) {
            jobs[i].request = *q;
            jobs[i].state = JOB_PENDING;
            jobs[i].ticket = next_ticket++;
            WAKE();
            UNLOCK();
            return 1;
        }
    }
    UNLOCK();
    return 0;
}

/* Result collection follows slot order, independently of execution order. */
int board_poll(BoardResult *r) {
    if (!board_worker_running()) {
        return 0;
    }
    LOCK();
    for (int i = 0; i < QUEUE; i++) {
        if (jobs[i].state == JOB_READY) {
            *r = jobs[i].result;
            jobs[i].state = JOB_FREE;
            UNLOCK();
            return 1;
        }
    }
    UNLOCK();
    return vault_worker_poll(r);
}
