#ifndef USERLOG_H
#define USERLOG_H
#include "userlog_read.h"

/** @file
 * @brief Runtime-owned connection ledger. Serialize access on the runtime thread.
 * No passwords, IP addresses or member database are stored here. Only serve
 * connections after a successful open or an explicit decision to disable logging.
 */

/** @brief Open a ledger using the default suffix.
 * @param[in] base Borrowed member or board path, without the .userlog suffix.
 * @return Nonzero on success. If the derived name does not fit, the current
 *         ledger is untouched. Otherwise the rules of userlog_open_file apply.
 */
int userlog_open(const char *base);

/** @brief Close the previous ledger, then lock, replay and maintain a new one.
 * @param[in] path Borrowed ledger filename, copied for retention on success.
 * @return Nonzero if ready. On failure no ledger remains open. Abort startup.
 *         Completed recovery writes are not rolled back.
 */
int userlog_open_file(const char *path);

/** @brief Release both journals and all replay state. Safe to repeat.
 * Disconnect live slots first for a normal shutdown. Closing alone writes no
 * logout events and does not change the startup policy.
 */
void userlog_close(void);

/** @brief Start recording a connection in a vacant slot.
 * @param[in] slot Runtime index below CONNECTION_MAX, starting at zero.
 * @param[in] transport Borrowed ledger label (TELNET or RAW).
 * @param[in] now Monotonic milliseconds for elapsed time.
 * @return Nonzero on success or when disabled. Zero for an invalid or occupied
 *         slot or a failed append. Do not retry a failed write.
 */
int userlog_connect(int slot, const char *transport, uint64_t now);

/** @brief Record a user change or checkpoint the active login.
 * @param[in] slot Runtime connection index.
 * @param[in] user Current member number or zero after logout.
 * @param[in] now Monotonic milliseconds.
 * @return Nonzero on success, including a disabled ledger or vacant slot.
 *         Zero on invalid input or storage failure. A previous logout may
 *         already be persistent when recording the new login fails.
 */
int userlog_update(int slot, uint32_t user, uint64_t now);

/** @brief Finish a connection and apply retention after a successful append.
 * @param[in] slot Runtime connection index.
 * @param[in] now Monotonic milliseconds.
 * @return Nonzero on success, including a disabled ledger or vacant slot.
 *         Zero on invalid slot, append failure or retention failure. A zero
 *         result does not imply that the disconnect can be safely repeated.
 */
int userlog_disconnect(int slot, uint64_t now);

extern unsigned userlog_keep; /**< Maximum closed connections to keep, zero for unlimited. */
extern int userlog_public;    /**< Startup policy flag checked by the activity core. */

/** @brief Retain closed connections under the existing ledger lock.
 * @return Nonzero on success or if no work is needed. Zero on failure.
 *         During service the caller still owns the ledger and must close it.
 */
int userlog_maintain(void);
#endif
