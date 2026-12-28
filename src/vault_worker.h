#ifndef VAULT_WORKER_H
#define VAULT_WORKER_H
#include "board.h"
#include "principal.h"
#include "vault_commands.h"
#include "vault_worker_session.h"
int vault_worker_start(void);
void vault_worker_stop(void);
/* Owner and SIGOP changes need a subject resolved by the account worker. */
static inline int vault_worker_needs_target(const BoardRequest *q) {
    return q->op == 'Y' && (q->action == VAULT_CMD_OWNER || q->action == VAULT_CMD_BOARDSIGOP);
}

/* target_body is the resolved argument for those two commands, NULL otherwise.
 * Copy inputs only on admission. No caller-owned pointer is retained.
 * A well-formed request may advance the account epoch even on rejection. */
int vault_worker_submit(const BoardRequest *q, const Principal *p, const char *target_body);
int vault_worker_poll(BoardResult *);
/* The board owner publishes revocation.
 * No member-store pointer or lock crosses into the I/O worker. */
void vault_worker_account(uint32_t user, uint32_t epoch);
void vault_worker_health(int healthy);
#endif
