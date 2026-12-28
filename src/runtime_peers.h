#ifndef LINER_RUNTIME_PEERS_H
#define LINER_RUNTIME_PEERS_H

/** @file
 * @brief Stable connection slots owned by a single event loop.
 */
#include "runtime_transfer.h"
#include "doors.h"
/* WinSock pulls in the registry macros. Parse session types first. */
#include "runtime_io.h"

typedef struct RuntimePeers RuntimePeers;

/** The socket identifies occupancy even before the session has been initialized.
 * A live slot cannot move: terminal and session callbacks borrow its storage.
 */
typedef struct {
    RuntimeSocket fd;
    RuntimePeers *owner; /**< Borrowed from attach through release, including partial startup. */
    char peer[64];
    int userlog_registered;
    TerminalEncoding initial_encoding; /**< Channel default, independent of the live converter. */
    ConnectionClock clock;
    LnSsh *ssh;
    int ssh_input_held, charset_explicit;
    Door *door;
    RuntimeTransfer transfer;
    /* Each of the remaining members owns its own cleanup on drop. */
    Session app;
    Terminal terminal;
    RuntimeIo io;
} Connection;

/** Count all attached sockets, including authentication and final output drain.
 * Keep the table at a stable address until all its slots have been released.
 */
struct RuntimePeers {
    Connection *slots;
    int capacity;
    int scan_end; /**< One past the last occupied slot or zero. */
    unsigned occupied;
    unsigned long next_session_id; /**< Never rolled back when a slot is released. */
};

/** Start each traversal with an independent zeroed cursor. */
typedef struct {
    int next;
    int slot; /**< Valid together with current after a successful advance. */
    Connection *current;
} ConnectionCursor;

/** Initialize a zeroed table for a configured capacity in 1..CONNECTION_MAX.
 * @return Nonzero on success, zero without changing the empty table on failure.
 */
int runtime_peers_init(RuntimePeers *peers, int capacity);

/** Free the table only after the caller has dropped all live connections. */
void runtime_peers_dispose(RuntimePeers *peers);

/** Look up storage, including an unused slot, or return NULL if out of range.
 * A slot number alone establishes neither identity nor ownership of a reply.
 */
Connection *runtime_peers_at(const RuntimePeers *peers, int slot);

/** Door and transfer replies require the original socket session after slot
 * lookup. Session Core separately checks ordinary replies and password changes.
 */
static inline int runtime_peer_transport_matches(const Connection *c, unsigned long session) {
    return c->fd != RUNTIME_SOCKET_INVALID && c->app.core.id == session;
}

/** Check the process-wide ID budget before preparing a socket. No reservation. */
int runtime_peers_session_available(const RuntimePeers *peers);

/** Consume an ID only after the channel opens, immediately before session init.
 * @return A nonzero ID even if the ensuing init fails, or zero if exhausted.
 */
unsigned long runtime_peers_take_session_id(RuntimePeers *peers);

/** Return the lowest free index or -1. No reservation is made. */
int runtime_peers_first_free(const RuntimePeers *peers);

/** Attach a prepared socket before session callbacks can query the online count.
 * @return A stable slot or NULL if invalid or occupied. On failure the caller
 * retains the socket. On success even a partial start must follow normal teardown.
 */
Connection *runtime_peers_attach(RuntimePeers *peers, int slot, RuntimeSocket fd);

/** Index of a live attachment in its owning table, including partial startup.
 * Only valid from successful attach until release. Does not establish identity.
 */
int runtime_peers_slot(const Connection *connection);

/** Release an attached slot after closing its transports and disposing its
 * session, terminal and I/O buffers. Erases the remaining connection metadata.
 */
void runtime_peers_release(Connection *connection);

/** Visit attached slots in ascending order, testing occupancy at visit time.
 * @return Nonzero when the cursor holds a connection. The caller can drop that
 * connection before advancing again. Exhaustion clears current.
 */
int runtime_peers_next(const RuntimePeers *peers, ConnectionCursor *cursor);

#endif
