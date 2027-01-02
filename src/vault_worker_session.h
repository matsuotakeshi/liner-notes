#ifndef LINER_VAULT_WORKER_SESSION_H
#define LINER_VAULT_WORKER_SESSION_H

/** @file
 * @brief Publish slot lifetimes to the vault worker without exposing its queue.
 */

/** @brief Publish a runtime slot change. Ignore updates while the worker is stopped.
 * @param[in] slot Connection index. Negative and out-of-range indices are ignored.
 * @param[in] session Runtime session ID, including during partial startup rollback.
 * @param[in] active Nonzero installs or replaces the slot. Zero deactivates it
 * only when the ID still matches, so a late disconnect cannot revoke a new session.
 */
void vault_worker_session(int slot, unsigned long session, int active);

#endif
