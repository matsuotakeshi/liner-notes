#include "app_limits.h"
#include "vault_worker.h"
#include "vault_bridge.h"
#include <string.h>
#include <stdio.h>
#include <openssl/crypto.h>
#include "worker_thread.h"

static WorkerThread worker = WORKER_THREAD_INITIALIZER;

/* A helper has at most one outstanding authenticated request. Keep its
 * capacity separate: a full transfer fleet must neither starve its own
 * publishers nor exhaust the ordinary vault queue. All jobs still share
 * ticket ordering, revocation checks and the same worker. */
#define ORDINARY_JOBS 16
#define JOBS (ORDINARY_JOBS + ZMODEM_MAX)
typedef enum { JOB_FREE, JOB_PENDING, JOB_RUNNING, JOB_READY } JobState;
typedef struct {
    JobState state;
    uint64_t ticket;
    BoardRequest request;
    BoardResult result;
    Principal principal;
} Job;
static Job jobs[JOBS];
static struct {
    unsigned long id;
    int active;
} sessions[CONNECTION_MAX];
static uint32_t epochs[(MEMBER_MAX + 1)];
static uint64_t next_ticket;
static int running, ending, healthy;

static int valid_locked(const BoardRequest *q) {
    return !ending && healthy && q->slot >= 0 && q->slot < CONNECTION_MAX &&
           sessions[q->slot].active && sessions[q->slot].id == q->session && q->user > 0 &&
           q->user <= MEMBER_MAX && epochs[q->user] == q->user_epoch;
}

static int guard(void *context) {
    const Job *j = context;
    worker_lock(&worker);
    int ok = valid_locked(&j->request);
    worker_unlock(&worker);
    return ok;
}

static int resolve(void *context, uint32_t user, uint32_t epoch, Principal *p) {
    Job *j = context;
    if (user != j->request.user || epoch != j->request.user_epoch || !guard(j)) {
        return 0;
    }
    *p = j->principal;
    return 1;
}

/* Both capacity pools share a single ticket order under the queue lock. */
static Job *oldest_pending_locked(void) {
    Job *oldest = NULL;
    for (int i = 0; i < JOBS; i++) {
        Job *candidate = &jobs[i];
        if (candidate->state == JOB_PENDING && (!oldest || candidate->ticket < oldest->ticket)) {
            oldest = candidate;
        }
    }
    return oldest;
}

/* An empty body is meaningful for settings and resolved account commands. */
static const char *command_argument(const BoardRequest *q) {
    if (*q->body || q->action == VAULT_CMD_DESCRIPTION || q->action == VAULT_CMD_BOARDSET ||
        q->action >= VAULT_CMD_OWNER) {
        return q->body;
    }
    return q->title;
}

static void dispatch_request(IdentityProvider identity, const BoardRequest *q, BoardResult *r) {
    if (q->op == 'Y') {
        vault_bridge_execute(identity, q->user, q->user_epoch, q->action, q->number,
                             command_argument(q), r);
    } else if (q->op == '^') {
        vault_bridge_binary(identity, q, r);
    } else {
        vault_bridge_transfer(identity, q->user, q->user_epoch, q->body,
                              q->zcontrol ? (unsigned)q->scope : 0, r);
    }
}

static void set_reply_route(const BoardRequest *q, BoardResult *r) {
    r->structured = q->structured;
    r->sigop = -1;
    r->session = q->session;
    r->slot = q->slot;
    r->zcontrol = q->zcontrol;
}

static void mark_revoked(BoardResult *r) {
    r->revoked = 1;
    r->feedback.failed = 1;
    strcpy(r->text, "ERR session revoked\r\n");
}

/* The running slot belongs to this consumer until publication. Do not hold
 * the queue lock across bridge calls, including the identity checks. */
static void process_job(Job *j) {
    BoardRequest *q = &j->request;
    BoardResult *r = &j->result;
    memset(r, 0, sizeof(*r));
    set_reply_route(q, r);

    IdentityProvider identity = {j, resolve};
    vault_bridge_guard(guard, j);
    if (!guard(j)) {
        mark_revoked(r);
    } else {
        dispatch_request(identity, q, r);
    }
    vault_bridge_guard(NULL, NULL);
    if (q->op == 'Y' && (q->action == VAULT_CMD_PASSWORD || q->action == VAULT_CMD_UNLOCK)) {
        OPENSSL_cleanse(q->body, sizeof(q->body));
    }
}

/* Check and publish under one lock. A revoked reply carries only its route
 * and failure notification, never a partial binary frame or editor data. */
static void publish_locked(Job *j) {
    if (!valid_locked(&j->request)) {
        OPENSSL_cleanse(&j->result, sizeof(j->result));
        set_reply_route(&j->request, &j->result);
        mark_revoked(&j->result);
    }
    j->state = JOB_READY;
    board_completion_notify();
}

static void run_queue(void) {
    worker_lock(&worker);
    for (;;) {
        Job *j = oldest_pending_locked();
        if (!j) {
            if (ending) {
                break;
            }
            worker_wait(&worker);
            continue;
        }
        j->state = JOB_RUNNING;
        worker_unlock(&worker);
        process_job(j);
        worker_lock(&worker);
        publish_locked(j);
    }
    worker_unlock(&worker);
}

int vault_worker_start(void) {
    memset(jobs, 0, sizeof(jobs));
    memset(sessions, 0, sizeof(sessions));
    memset(epochs, 0, sizeof(epochs));
    ending = 0;
    healthy = 1;
    next_ticket = 1;
    if (!worker_start(&worker, run_queue)) {
        return 0;
    }
    running = 1;
    return 1;
}

void vault_worker_session(int slot, unsigned long id, int active) {
    if (!running || slot < 0 || slot >= CONNECTION_MAX) {
        return;
    }
    worker_lock(&worker);
    if (active || sessions[slot].id == id) {
        sessions[slot].id = id;
        sessions[slot].active = active;
    }
    worker_unlock(&worker);
}

/* Called with a validated account number and the worker lock held.
 * A newer epoch revokes older jobs even when admission fails. */
static void advance_epoch_locked(uint32_t user, uint32_t epoch) {
    if (epoch > epochs[user]) {
        epochs[user] = epoch;
    }
}

void vault_worker_account(uint32_t user, uint32_t epoch) {
    if (!running || !user || user > MEMBER_MAX) {
        return;
    }
    worker_lock(&worker);
    advance_epoch_locked(user, epoch);
    worker_unlock(&worker);
}

void vault_worker_health(int ok) {
    if (running) {
        worker_lock(&worker);
        healthy = ok;
        worker_unlock(&worker);
    }
}

/* Select only from the caller's pool. No slot changes ownership until
 * the producer has copied an admitted request under the same lock. */
static Job *free_job_locked(const BoardRequest *q) {
    const int first = q->zcontrol ? ORDINARY_JOBS : 0;
    const int limit = q->zcontrol ? JOBS : ORDINARY_JOBS;
    for (int i = first; i < limit; i++) {
        if (jobs[i].state == JOB_FREE) {
            return &jobs[i];
        }
    }
    return NULL;
}

int vault_worker_submit(const BoardRequest *q, const Principal *p, const char *target_body) {
    if (!running || !q->user || q->user > MEMBER_MAX) {
        return 0;
    }
    if (vault_worker_needs_target(q) != (target_body != NULL)) {
        return 0;
    }
    size_t length = target_body ? strlen(target_body) : 0;
    if (length >= sizeof(q->body)) {
        return 0;
    }
    worker_lock(&worker);
    advance_epoch_locked(q->user, q->user_epoch);
    /* A rejected request may contain a password. Leave free slots untouched. */
    Job *j = valid_locked(q) ? free_job_locked(q) : NULL;
    if (j) {
        j->request = *q;
        if (target_body) {
            memcpy(j->request.body, target_body, length + 1);
        }
        j->principal = *p;
        j->ticket = next_ticket++;
        j->state = JOB_PENDING;
        worker_wake(&worker);
    }
    worker_unlock(&worker);
    return j != NULL;
}

int vault_worker_poll(BoardResult *r) {
    if (!running) {
        return 0;
    }
    worker_lock(&worker);
    for (int i = 0; i < JOBS; i++) {
        if (jobs[i].state == JOB_READY) {
            *r = jobs[i].result;
            OPENSSL_cleanse(&jobs[i], sizeof(jobs[i]));
            worker_unlock(&worker);
            return 1;
        }
    }
    worker_unlock(&worker);
    return 0;
}

void vault_worker_stop(void) {
    if (!running) {
        return;
    }
    worker_stop_and_join(&worker, &ending);
    running = 0;
    OPENSSL_cleanse(jobs, sizeof(jobs));
}
