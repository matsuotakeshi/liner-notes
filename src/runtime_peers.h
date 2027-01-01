#ifndef LINER_RUNTIME_PEERS_H
#define LINER_RUNTIME_PEERS_H

/** @file
 * @brief Stable connection slots owned by a single event loop.
 */
#include "runtime_transfer.h"
#include "doors.h"
/* WinSock pulls in the registry macros. Parse session types first. */
#include "runtime_io.h"

/** Table shared by all connections in one event loop. */
typedef struct RuntimePeers RuntimePeers;

/** The socket identifies occupancy even before the session has been initialized.
 * A live slot cannot move: terminal and session callbacks borrow its storage.
 */
typedef struct {
    RuntimeSocket fd;       /**< Original socket owned until teardown, invalid for a vacant slot. */
    RuntimePeers *owner;    /**< Borrowed from attach through release, including partial startup. */
    char peer[64];          /**< Formatted remote address for the connection report. */
    int userlog_registered; /**< Whether the connection log accepted the initial record. */
    TerminalEncoding initial_encoding; /**< Channel default, independent of the live converter. */
    ConnectionClock clock;             /**< Session and idle timers for this attachment. */
    LnSsh *ssh;                        /**< Optional SSH state owning a duplicate socket. */
    /** Defer application input while SSH control messages are pending. */
    int ssh_input_held, charset_explicit; /**< Explicit charset overrides saved settings. */
    Door *door;               /**< Active Door or NULL. Stop before releasing the slot. */
    RuntimeTransfer transfer; /**< Transfer state owned until the helper stops. */
    /* Each of the remaining members owns its own cleanup on drop. */
    Session app;       /**< BBS session borrowing callbacks from this slot. */
    Terminal terminal; /**< Terminal decoder and live encoding converter. */
    RuntimeIo io;      /**< Connection buffers used by both text and binary traffic. */
} Connection;

/** Count all attached sockets, including authentication and final output drain.
 * Keep the table at a stable address until all its slots have been released.
 */
struct RuntimePeers {
    Connection *slots;             /**< Stable array allocated once per table. */
    int capacity;                  /**< Maximum number of attached sockets. */
    int scan_end;                  /**< One past the last occupied slot or zero. */
    unsigned occupied;             /**< Number of live sockets, excluding holes. */
    unsigned long next_session_id; /**< Never rolled back when a slot is released. */
};

/** Start each traversal with an independent zeroed cursor. */
typedef struct {
    int next;            /**< First index still to inspect. */
    int slot;            /**< Valid together with current after a successful advance. */
    Connection *current; /**< Borrowed slot until release, NULL upon exhaustion. */
} ConnectionCursor;

/**
 * @brief Initialize a zeroed table for a configured capacity in 1..CONNECTION_MAX.
 * @param peers Empty table owned by the event loop.
 * @param capacity Maximum simultaneous attachments, including startup and shutdown.
 * @return Nonzero on success, zero without changing the empty table on failure.
 */
int runtime_peers_init(RuntimePeers *peers, int capacity);

/**
 * @brief Free the table only after the caller has dropped all live connections.
 * @param peers Table reset to zero. All slot pointers and cursors expire.
 */
void runtime_peers_dispose(RuntimePeers *peers);

/**
 * @brief Look up storage, including an unused slot, or return NULL if out of range.
 * A slot number alone establishes neither identity nor ownership of a reply.
 * @param peers Table whose storage remains stable until disposal.
 * @param slot Zero-based index, including holes below the scan limit.
 * @return Borrowed slot storage or NULL outside the allocated range.
 */
Connection *runtime_peers_at(const RuntimePeers *peers, int slot);

/**
 * @brief Door and transfer replies require the original socket session after slot
 * lookup. Session Core separately checks ordinary replies and password changes.
 * @param c Borrowed slot returned by runtime_peers_at(), after checking for NULL.
 * @param session Original nonzero session ID carried by the completion.
 * @return Nonzero if the slot still has a socket with the same session ID.
 */
static inline int runtime_peer_transport_matches(const Connection *c, unsigned long session) {
    return c->fd != RUNTIME_SOCKET_INVALID && c->app.core.id == session;
}

/**
 * @brief Check the process-wide ID budget before preparing a socket.
 * @param peers Event loop table shared by the listeners.
 * @return Nonzero if another ID can be issued. No reservation is made.
 */
int runtime_peers_session_available(const RuntimePeers *peers);

/**
 * @brief Consume an ID only after the channel opens, immediately before session init.
 * @param peers Owning table whose next ID advances only on success.
 * @return A nonzero ID even if the ensuing init fails, or zero if exhausted.
 */
unsigned long runtime_peers_take_session_id(RuntimePeers *peers);

/**
 * @brief Find the first hole or the next unused slot without reserving it.
 * @param peers Event loop table, including connections still draining output.
 * @return Lowest free index or -1 when full.
 */
int runtime_peers_first_free(const RuntimePeers *peers);

/**
 * @brief Attach a prepared socket before session callbacks can query the online count.
 * @param peers Table in which to publish the socket.
 * @param slot Zero-based index of a vacant slot.
 * @param fd Valid socket owned by the caller until attachment succeeds.
 * @return A stable slot or NULL if invalid or occupied. On failure the caller
 * retains the socket. On success even a partial start must follow normal teardown.
 */
Connection *runtime_peers_attach(RuntimePeers *peers, int slot, RuntimeSocket fd);

/**
 * @brief Index of a live attachment in its owning table, including partial startup.
 * @param connection Attached slot before release, even during partial startup.
 * @return Zero-based index in the current table. This does not establish identity.
 */
int runtime_peers_slot(const Connection *connection);

/**
 * @brief Release an attached slot after closing its transports and disposing its
 * session, terminal and I/O buffers. Erases the remaining connection metadata.
 * @param connection Slot to mark vacant. A vacant slot is left unchanged.
 */
void runtime_peers_release(Connection *connection);

/**
 * @brief Visit attached slots in ascending order, testing occupancy at visit time.
 * @param peers Live table, which must outlast traversal.
 * @param cursor Independent traversal state, initially zeroed.
 * @return Nonzero when the cursor holds a connection. The caller can drop that
 * connection before advancing again. Exhaustion clears current.
 */
int runtime_peers_next(const RuntimePeers *peers, ConnectionCursor *cursor);

#endif
