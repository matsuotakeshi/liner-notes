#ifndef VAULT_WORKER_H
#define VAULT_WORKER_H
#include "board.h"
#include "principal.h"
#include "vault_commands.h"
int vault_worker_start(void);
void vault_worker_stop(void);
/* Owner and SIGOP changes need a subject resolved by the account worker. */
static inline int vault_worker_needs_target(const BoardRequest *q) {
    return q->op == 'Y' && (q->action == VAULT_CMD_OWNER || q->action == VAULT_CMD_BOARDSIGOP);
}

/* target_body is the resolved argument for those two commands, NULL otherwise.
 * Copy all inputs before returning. No caller-owned pointer is retained. */
int vault_worker_submit(const BoardRequest *q, const Principal *p, const char *target_body);
int vault_worker_poll(BoardResult *);
/* Runtime publishes connection lifetimes; board owner publishes revocation.
 * No member-store pointer or lock crosses into the I/O worker. */
void vault_worker_session(int slot, unsigned long session, int active);
void vault_worker_account(uint32_t user, uint32_t epoch);
void vault_worker_health(int healthy);
#endif
