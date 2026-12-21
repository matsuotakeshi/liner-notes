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
typedef struct {
    int state;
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
static int valid_locked(const Job *j) {
    const BoardRequest *q = &j->request;
    return !ending && healthy && q->slot >= 0 && q->slot < CONNECTION_MAX &&
           sessions[q->slot].active && sessions[q->slot].id == q->session && q->user > 0 &&
           q->user <= MEMBER_MAX && epochs[q->user] == q->user_epoch;
}
static int guard(void *context) {
    worker_lock(&worker);
    int ok = valid_locked(context);
    worker_unlock(&worker);
    return ok;
}
static int resolve(void *context, uint32_t user, uint32_t epoch, Principal *p) {
    Job *j = context;
    if (user != j->request.user || epoch != j->request.user_epoch || !guard(j))
        return 0;
    *p = j->principal;
    return 1;
}
static void run_queue(void) {
    worker_lock(&worker);
    for (;;) {
        int index = -1;
        for (int i = 0; i < JOBS; i++)
            if (jobs[i].state == 1 && (index < 0 || jobs[i].ticket < jobs[index].ticket))
                index = i;
        if (index < 0) {
            if (ending)
                break;
            worker_wait(&worker);
            continue;
        }
        Job *j = &jobs[index];
        j->state = 2;
        worker_unlock(&worker);
        BoardRequest *q = &j->request;
        BoardResult *r = &j->result;
        memset(r, 0, sizeof(*r));
        r->structured = q->structured;
        r->sigop = -1;
        r->session = q->session;
        r->slot = q->slot;
        r->zcontrol = q->zcontrol;
        IdentityProvider identity = {j, resolve};
        vault_bridge_guard(guard, j);
        if (!guard(j)) {
            r->revoked = 1;
            (r->feedback.failed = 1, strcpy(r->text, "ERR session revoked\r\n"));
        } else if (q->op == 'Y')
            vault_bridge_execute(identity, q->user, q->user_epoch, q->action, q->number,
                                 (*q->body || q->action == VAULT_CMD_DESCRIPTION ||
                                  q->action == VAULT_CMD_BOARDSET || q->action >= VAULT_CMD_OWNER)
                                     ? q->body
                                     : q->title,
                                 r);
        else if (q->op == '^')
            vault_bridge_binary(identity, q, r);
        else
            vault_bridge_transfer(identity, q->user, q->user_epoch, q->body,
                                  q->zcontrol ? (unsigned)q->scope : 0, r);
        vault_bridge_guard(NULL, NULL);
        if (q->op == 'Y' && (q->action == VAULT_CMD_PASSWORD || q->action == VAULT_CMD_UNLOCK))
            OPENSSL_cleanse(q->body, sizeof(q->body));
        if (!guard(j)) {
            memset(&r->feedback, 0, sizeof(r->feedback));
            memset(&r->content, 0, sizeof(r->content));
            memset(&r->page, 0, sizeof(r->page));
            OPENSSL_cleanse(r->draft_body, sizeof(r->draft_body));
            r->binary_size = 0;
            r->revoked = 1;
            (r->feedback.failed = 1, strcpy(r->text, "ERR session revoked\r\n"));
        }
        worker_lock(&worker);
        j->state = 3;
        board_completion_notify();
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
    if (!running || slot < 0 || slot >= CONNECTION_MAX)
        return;
    worker_lock(&worker);
    if (active || sessions[slot].id == id) {
        sessions[slot].id = id;
        sessions[slot].active = active;
    }
    worker_unlock(&worker);
}
void vault_worker_account(uint32_t user, uint32_t epoch) {
    if (!running || !user || user > MEMBER_MAX)
        return;
    worker_lock(&worker);
    if (epoch > epochs[user])
        epochs[user] = epoch;
    worker_unlock(&worker);
}
void vault_worker_health(int ok) {
    if (running) {
        worker_lock(&worker);
        healthy = ok;
        worker_unlock(&worker);
    }
}
int vault_worker_submit(const BoardRequest *q, const Principal *p, const char *target_body) {
    if (!running || !q->user || q->user > MEMBER_MAX)
        return 0;
    if (vault_worker_needs_target(q) != (target_body != NULL)) {
        return 0;
    }
    size_t length = target_body ? strlen(target_body) : 0;
    if (length >= sizeof(q->body)) {
        return 0;
    }
    worker_lock(&worker);
    if (epochs[q->user] < q->user_epoch)
        epochs[q->user] = q->user_epoch;
    const int first = q->zcontrol ? ORDINARY_JOBS : 0;
    const int limit = q->zcontrol ? JOBS : ORDINARY_JOBS;
    for (int i = first; i < limit; i++)
        if (!jobs[i].state) {
            Job *j = &jobs[i];
            j->request = *q;
            if (target_body) {
                memcpy(j->request.body, target_body, length + 1);
            }
            j->principal = *p;
            if (!valid_locked(j)) {
                worker_unlock(&worker);
                return 0;
            }
            j->ticket = next_ticket++;
            j->state = 1;
            worker_wake(&worker);
            worker_unlock(&worker);
            return 1;
        }
    worker_unlock(&worker);
    return 0;
}
int vault_worker_poll(BoardResult *r) {
    if (!running)
        return 0;
    worker_lock(&worker);
    for (int i = 0; i < JOBS; i++)
        if (jobs[i].state == 3) {
            *r = jobs[i].result;
            OPENSSL_cleanse(&jobs[i], sizeof(jobs[i]));
            worker_unlock(&worker);
            return 1;
        }
    worker_unlock(&worker);
    return 0;
}
void vault_worker_stop(void) {
    if (!running)
        return;
    worker_lock(&worker);
    ending = 1;
    worker_wake(&worker);
    worker_unlock(&worker);
    worker_join(&worker);
    running = 0;
    OPENSSL_cleanse(jobs, sizeof(jobs));
}
