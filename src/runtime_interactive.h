#ifndef LINER_RUNTIME_INTERACTIVE_H
#define LINER_RUNTIME_INTERACTIVE_H

/** @file
 * @brief Terminal output, buffered input and session binary frames.
 */
#include "runtime_peers.h"

/**
 * @brief Restore a member encoding or the initial encoding on identity change.
 * @param[in,out] context Live Connection borrowed for this call. An explicit
 *     choice on the current connection takes precedence.
 * @param[in] saved Member preference or CHARSET_UNSET on logout or reset.
 */
void runtime_interactive_restore(void *context, TerminalEncoding saved);

/**
 * @brief Bind session callbacks to an attached slot.
 * @param[in] connection Slot that must stay attached while the callbacks are in use.
 * @return A callback table borrowing the slot. The online count follows the live
 *     owner table. An empty output queue does not confirm remote receipt.
 */
SessionIO runtime_interactive_io(Connection *connection);

/**
 * @brief Queue session output and redraw a pending line when the UI requests it.
 * @param[in,out] context Live Connection borrowed for this call.
 * @param[in] data Borrowed bytes, not necessarily NUL-terminated.
 * @param[in] size Length of data in bytes.
 * @return Zero on failure. Some output may already be queued, so do not retry.
 */
int runtime_interactive_write(void *context, const char *data, size_t size);

/**
 * @brief Check for actionable input before polling.
 * @param[in] connection Slot with the latest buffered bytes and output pressure.
 * @return Nonzero for buffered input with output space and a ready session.
 *     Empty input or output pressure avoids querying session readiness.
 */
int runtime_interactive_buffered(const Connection *connection);

/**
 * @brief Tick the session and decode at most one frame or terminal event.
 * @param[in,out] connection Live slot. A buffered scan interrupt takes priority
 *     over starting the next article when input is allowed.
 * @param[in] now Monotonic milliseconds for the session tick and input events.
 * @param[in] allow_input Zero while earlier transport controls are pending.
 *     Otherwise the decoder rechecks readiness after the tick.
 * @return Nonzero to retain the connection and any unconsumed suffix. On zero
 *     the event loop must drop the connection, including all buffered input.
 */
int runtime_interactive_advance(Connection *connection, uint64_t now, int allow_input);

#endif
