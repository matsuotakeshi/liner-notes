#ifndef LINER_RUNTIME_POLL_H
#define LINER_RUNTIME_POLL_H

/** @file
 * @brief One poll pass over borrowed descriptors, independent of session lifetimes.
 */
#include "app_limits.h"
#include "runtime_socket.h"
#ifdef _WIN32
typedef WSAPOLLFD RuntimePollFd; /**< Winsock poll entry. */
#else
#include <poll.h>
typedef struct pollfd RuntimePollFd; /**< POSIX poll entry. */
#endif

/** Negative tags cannot name a connection. Board and transfer wakeups
 * both defer work to the next pump. Reserve three entries for
 * the plain and SSH listeners and the board notification descriptor.
 */
enum {
    RUNTIME_POLL_WAKE = -1,
    RUNTIME_POLL_SSH = -2,
    RUNTIME_POLL_LISTENER = -3,
    RUNTIME_POLL_CAPACITY = CONNECTION_MAX + ZMODEM_MAX + 3
};

/** Only the prefix below count is live. */
typedef struct {
    RuntimePollFd fds[RUNTIME_POLL_CAPACITY]; /**< Native entries in registration order. */
    int slots[RUNTIME_POLL_CAPACITY]; /**< Connection slot or negative role for each entry. */
    unsigned count;                   /**< Number of registered entries. */
    int timeout_ms;                   /**< Wait budget for this pass, in milliseconds. */
} RuntimePoll;

/** Initialize remaining with a nonnegative poll result and zero all other fields.
 * Each readable listener borrows its exact entry from the poll batch.
 * Accept only after exhausting the cursor, before reusing the batch.
 * A NULL entry means no read event, even if other flags were reported.
 */
typedef struct {
    int remaining; /**< Ready entries not visited yet, including notifications. */
    unsigned next; /**< First unexamined index in the batch. */
    int slot;      /**< Valid together with events only on a successful advance. */
    short events;  /**< Native readiness flags for the current connection. */
    const RuntimePollFd *plain_ready; /**< Borrowed readable plain listener, if any. */
    const RuntimePollFd *ssh_ready;   /**< Borrowed readable SSH listener, if any. */
} RuntimeReady;

/** @brief Start a fresh pass with the plain listener and the default wait budget.
 * @param batch Caller-owned storage. Reusing it invalidates the previous cursor.
 * @param listener Borrowed plain listener registered for incoming connections.
 * @return Nonzero if the listener was registered.
 */
int runtime_poll_begin(RuntimePoll *batch, RuntimeSocket listener);

/** @brief Register a board or transfer notification for the next pump, without
 * consuming it. A negative descriptor disables this source and uses no space.
 * @param batch Current pass. A disabled source does not change the batch.
 * @param fd Borrowed notification descriptor, or a negative value to skip it.
 * @return Zero only if a present source does not fit.
 */
int runtime_poll_wakeup(RuntimePoll *batch, int fd);

/** @brief Append a socket or wakeup, clearing stale readiness from a previous pass.
 * @param batch Partially prepared array owned by the event loop.
 * @param fd Borrowed descriptor. This module never closes it.
 * @param events Native poll interests.
 * @param slot Existing connection slot or one of the negative tags above.
 * @return Nonzero on success. Failure leaves the prepared prefix intact.
 */
int runtime_poll_watch(RuntimePoll *batch, RuntimeSocket fd, short events, int slot);

/** Result of one native wait, including a wait with no events. */
typedef enum {
    RUNTIME_POLL_COMPLETE, /**< Ready descriptors or a normal timeout. */
    RUNTIME_POLL_RETRY,    /**< Check for shutdown and prepare a fresh batch. */
    RUNTIME_POLL_FAILED    /**< Fatal wait error. */
} RuntimePollStatus;

/** @brief Wait once on the prepared prefix and classify the native result immediately.
 * @param batch Prepared descriptors and timeout in milliseconds.
 * @param ready Reset on every call. Dispatch only on RUNTIME_POLL_COMPLETE.
 * @retval RUNTIME_POLL_COMPLETE Readiness or a normal timeout.
 * @retval RUNTIME_POLL_RETRY Retryable error. Start a fresh pass.
 * @retval RUNTIME_POLL_FAILED Permanent wait failure.
 */
RuntimePollStatus runtime_poll_wait(RuntimePoll *batch, RuntimeReady *ready);

/** @brief Visit ready connections in registration order without accepting new ones.
 * @param batch Unchanged since the successful wait.
 * @param ready Caller-owned cursor for this pass only.
 * @return Nonzero for one ready connection, zero when listeners may be accepted.
 */
int runtime_poll_next(const RuntimePoll *batch, RuntimeReady *ready);

#endif
