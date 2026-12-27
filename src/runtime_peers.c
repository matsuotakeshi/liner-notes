#define _POSIX_C_SOURCE 200809L
#include "runtime_peers.h"
#include "content_limits.h"
#include <openssl/crypto.h>
#include <stddef.h>
#include <stdlib.h>

int runtime_peers_init(RuntimePeers *peers, int capacity) {
    if (capacity < 1 || capacity > CONNECTION_MAX || peers->slots) {
        return 0;
    }
    Connection *slots = calloc((size_t)capacity, sizeof(*slots));
    if (!slots) {
        return 0;
    }
    for (int i = 0; i < capacity; i++) {
        slots[i].fd = RUNTIME_SOCKET_INVALID;
    }
    *peers = (RuntimePeers){.slots = slots, .capacity = capacity, .next_session_id = 1};
    return 1;
}

void runtime_peers_dispose(RuntimePeers *peers) {
    free(peers->slots);
    *peers = (RuntimePeers){0};
}

Connection *runtime_peers_at(const RuntimePeers *peers, int slot) {
    if (slot < 0 || slot >= peers->capacity) {
        return NULL;
    }
    return &peers->slots[slot];
}

int runtime_peers_session_available(const RuntimePeers *peers) {
    return peers->next_session_id && peers->next_session_id <= CONTENT_ID_MAX;
}

unsigned long runtime_peers_take_session_id(RuntimePeers *peers) {
    return runtime_peers_session_available(peers) ? peers->next_session_id++ : 0;
}

int runtime_peers_first_free(const RuntimePeers *peers) {
    /* No holes below scan_end: use the next slot unless the table is full. */
    if (peers->occupied == (unsigned)peers->scan_end) {
        return peers->scan_end < peers->capacity ? peers->scan_end : -1;
    }
    for (int i = 0; i < peers->scan_end; i++) {
        if (peers->slots[i].fd == RUNTIME_SOCKET_INVALID) {
            return i;
        }
    }
    return -1;
}

Connection *runtime_peers_attach(RuntimePeers *peers, int slot, RuntimeSocket fd) {
    Connection *c = runtime_peers_at(peers, slot);
    if (!c || c->fd != RUNTIME_SOCKET_INVALID || fd == RUNTIME_SOCKET_INVALID) {
        return NULL;
    }
    c->fd = fd;
    c->owner = peers;
    peers->occupied++;
    if (slot >= peers->scan_end) {
        peers->scan_end = slot + 1;
    }
    return c;
}

int runtime_peers_slot(const Connection *connection) {
    /* Attached connections never move. The array holds at most CONNECTION_MAX
     * elements, and the session itself may not have been initialized yet. */
    return (int)(connection - connection->owner->slots);
}

void runtime_peers_release(Connection *connection) {
    if (connection->fd == RUNTIME_SOCKET_INVALID) {
        return;
    }
    RuntimePeers *peers = connection->owner;
    OPENSSL_cleanse(connection, offsetof(Connection, app));
    connection->fd = RUNTIME_SOCKET_INVALID;
    peers->occupied--;
    while (peers->scan_end > 0 && peers->slots[peers->scan_end - 1].fd == RUNTIME_SOCKET_INVALID) {
        peers->scan_end--;
    }
}

int runtime_peers_next(const RuntimePeers *peers, ConnectionCursor *cursor) {
    while (cursor->next < peers->scan_end) {
        int slot = cursor->next++;
        Connection *c = &peers->slots[slot];
        if (c->fd != RUNTIME_SOCKET_INVALID) {
            cursor->slot = slot;
            cursor->current = c;
            return 1;
        }
    }
    cursor->current = NULL;
    return 0;
}
