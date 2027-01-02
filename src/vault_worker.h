#ifndef VAULT_WORKER_H
#define VAULT_WORKER_H
#include "board.h"
#include "principal.h"
#include "vault_commands.h"
#include "vault_worker_session.h"

/** @file
 * @brief Single-consumer queue between the board owner and vault services.
 *
 * Start before publishing sessions. Stop producers and finish polling before
 * shutdown. The worker owns copies of requests, never member-store pointers.
 */

/** @brief Start the consumer once with no active slots or outstanding requests.
 * @return Nonzero on success. On failure no consumer needs joining.
 */
int vault_worker_start(void);

/** @brief Revoke outstanding work, join the consumer and erase queued data.
 * Does nothing if the worker has not started or has already stopped.
 */
void vault_worker_stop(void);

/** @brief Check whether the account worker must resolve the target before submission.
 * @param[in] q Borrowed request.
 * @return Nonzero only for vault owner and board SIGOP changes.
 */
static inline int vault_worker_needs_target(const BoardRequest *q) {
    return q->op == 'Y' && (q->action == VAULT_CMD_OWNER || q->action == VAULT_CMD_BOARDSIGOP);
}

/** @brief Queue a request without retaining caller-owned pointers.
 * @param[in] q Borrowed request with authenticated slot, session and account epoch.
 * @param[in] p Borrowed principal resolved for that account.
 * @param[in] target_body Resolved NUL-terminated argument when vault_worker_needs_target()
 * is true, otherwise NULL. It must fit in the request body including the terminator.
 * @return Nonzero if copied into the ordinary or transfer pool. Zero on rejection.
 * @note An attempt with valid account number and argument shape can advance
 * the account epoch even when the session is invalid or the pool is full.
 */
int vault_worker_submit(const BoardRequest *q, const Principal *p, const char *target_body);

/** @brief Take one published reply and erase its queue slot.
 * @param[out] result Caller-owned copy. Unchanged when no reply is available.
 * @return Nonzero if a reply was taken, including failure and revocation.
 * @note Check the destination session again before delivery. A slot may have
 * been recycled since publication. Polling does not guarantee ticket order.
 */
int vault_worker_poll(BoardResult *result);

/** @brief Publish an account epoch without passing a member-store lock to the worker.
 * @param[in] user Account number. Zero and out-of-range values are ignored.
 * @param[in] epoch New authentication generation. Older values cannot roll it back.
 */
void vault_worker_account(uint32_t user, uint32_t epoch);

/** @brief Publish service health while the worker is running.
 * @param[in] healthy Zero rejects submissions and invalidates requests at
 * subsequent checks until a nonzero health update.
 */
void vault_worker_health(int healthy);
#endif
