#ifndef LINER_VAULT_WORKER_SESSION_H
#define LINER_VAULT_WORKER_SESSION_H

/** @file
 * @brief Publish slot lifetimes to the vault worker without exposing its queue.
 */

/** Only the runtime activates sessions. Deactivation is conditional on the
 * original session ID, including during rollback of a partial startup.
 */
void vault_worker_session(int slot, unsigned long session, int active);

#endif
