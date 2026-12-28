#ifndef LINER_RUNTIME_INTERACTIVE_H
#define LINER_RUNTIME_INTERACTIVE_H

/** @file
 * @brief Terminal output, buffered input and session binary frames.
 */
#include "runtime_peers.h"

/** Session callback on identity changes. Restore the member preference or
 * the channel's initial encoding unless the user chose one on this connection.
 * @param context Live Connection borrowed for this call.
 * @param saved Saved preference or CHARSET_UNSET on logout or reset.
 */
void runtime_interactive_restore(void *context, TerminalEncoding saved);

/** Bind session callbacks to an attached slot until release.
 * The online count follows the live owner table. An empty output queue
 * does not confirm remote receipt.
 */
SessionIO runtime_interactive_io(Connection *connection);

/** Queue session output, then redraw the pending line if requested by the UI.
 * @param context Live Connection borrowed for this call.
 * @param data Borrowed bytes, not necessarily NUL-terminated.
 * @param size Length of data in bytes.
 * @return Zero on failure. Some output may already be queued, so do not retry.
 */
int runtime_interactive_write(void *context, const char *data, size_t size);

/** Query before polling. Empty buffers or output pressure avoid querying the UI. */
int runtime_interactive_buffered(const Connection *connection);

/** Tick the session and handle at most one event. Pass zero for allow_input
 * while earlier transport controls are pending. Recheck readiness after the tick.
 * @return Nonzero to retain the connection and any unconsumed suffix. On zero
 * the event loop must drop the connection, including all buffered input.
 */
int runtime_interactive_advance(Connection *connection, uint64_t now, int allow_input);

#endif
