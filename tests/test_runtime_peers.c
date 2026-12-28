/* No real sockets: descriptor zero is live, only the native sentinel is vacant. */
#define _POSIX_C_SOURCE 200809L
#include "runtime_peers.h"
#include "content_limits.h"
#include <assert.h>
#include <stdio.h>

enum { SLOTS = 5 };

static void check_table(RuntimePeers *peers, unsigned mask) {
    int first = -1;
    int limit = 0;
    unsigned count = 0;
    ConnectionCursor cursor = {0};
    for (int i = 0; i < SLOTS; i++) {
        Connection *c = runtime_peers_at(peers, i);
        assert(c);
        if (!(mask & (1u << i))) {
            assert(c->fd == RUNTIME_SOCKET_INVALID);
            assert(!c->owner);
            if (first < 0) {
                first = i;
            }
            continue;
        }
        assert(runtime_peers_next(peers, &cursor));
        assert(cursor.slot == i && cursor.current == c && c->fd == (RuntimeSocket)i);
        assert(!runtime_peers_attach(peers, i, 20));
        assert(c->fd == (RuntimeSocket)i);
        assert(c->owner == peers && runtime_peers_slot(c) == i);
        count++;
        limit = i + 1;
    }
    assert(!runtime_peers_next(peers, &cursor) && !cursor.current);
    assert(peers->scan_end == limit && peers->occupied == count);
    assert(runtime_peers_first_free(peers) == first);
}

/* Refill every pattern of holes in ascending order and release while scanning.
 * An inner pass must neither advance the outer cursor nor visit released slots. */
static void reuse(RuntimePeers *peers, unsigned mask) {
    for (int i = SLOTS - 1; i >= 0; i--) {
        if (mask & (1u << i)) {
            assert(runtime_peers_attach(peers, i, (RuntimeSocket)i));
        }
    }
    check_table(peers, mask);
    int free_slot;
    while ((free_slot = runtime_peers_first_free(peers)) >= 0) {
        Connection *c = runtime_peers_attach(peers, free_slot, (RuntimeSocket)free_slot);
        assert(c && c == runtime_peers_at(peers, free_slot));
        mask |= 1u << free_slot;
        check_table(peers, mask);
    }
    ConnectionCursor outer = {0};
    while (runtime_peers_next(peers, &outer)) {
        check_table(peers, mask);
        Connection *c = outer.current;
        c->peer[0] = 'x';
        c->userlog_registered = 1;
        c->transfer.generation = 91;
        c->charset_explicit = 1;
        c->initial_encoding = CHARSET_EUC_JP;
        runtime_peers_release(c);
        assert(!c->peer[0] && !c->userlog_registered && !c->transfer.generation);
        assert(!c->charset_explicit && !c->initial_encoding);
        runtime_peers_release(c);
        mask &= ~(1u << outer.slot);
        check_table(peers, mask);
    }
    assert(!mask && !peers->occupied && !peers->scan_end);
}

static void trim_during_scan(RuntimePeers *peers) {
    Connection *first = runtime_peers_attach(peers, 0, 0);
    Connection *last = runtime_peers_attach(peers, 4, 4);
    assert(first && last);
    ConnectionCursor cursor = {0};
    assert(runtime_peers_next(peers, &cursor) && cursor.current == first);
    last->app.core.id = 55;
    assert(runtime_peer_transport_matches(last, 55));
    runtime_peers_release(last);
    assert(!runtime_peer_transport_matches(last, 55));
    assert(peers->scan_end == 1 && !runtime_peers_next(peers, &cursor));
    assert(runtime_peers_attach(peers, 4, 4) == last);
    last->app.core.id = 56;
    assert(!runtime_peer_transport_matches(last, 55));
    assert(runtime_peer_transport_matches(last, 56));
    assert(runtime_peers_next(peers, &cursor) && cursor.current == last);
    runtime_peers_release(last);
    runtime_peers_release(first);
    check_table(peers, 0);
}

static void session_ids(RuntimePeers *peers) {
    /* Attaching and releasing sockets alone did not spend any IDs. */
    assert(runtime_peers_session_available(peers));
    assert(runtime_peers_take_session_id(peers) == 1);
    Connection *c = runtime_peers_attach(peers, 0, 0);
    assert(c && runtime_peers_take_session_id(peers) == 2);
    runtime_peers_release(c);
    assert(runtime_peers_attach(peers, 0, 0) == c);
    assert(runtime_peers_take_session_id(peers) == 3);

    peers->next_session_id = CONTENT_ID_MAX;
    assert(runtime_peers_session_available(peers));
    assert(runtime_peers_take_session_id(peers) == CONTENT_ID_MAX);
    runtime_peers_release(c);
    assert(runtime_peers_first_free(peers) == 0);
    assert(!runtime_peers_session_available(peers));
    assert(!runtime_peers_take_session_id(peers));
    assert(peers->next_session_id == CONTENT_ID_MAX + 1u);
}

static void independent_tables(void) {
    RuntimePeers first = {0}, second = {0};
    assert(runtime_peers_init(&first, 2) && runtime_peers_init(&second, 1));
    Connection *a = runtime_peers_attach(&first, 0, 41);
    Connection *b = runtime_peers_attach(&second, 0, 42);
    Connection *c = runtime_peers_attach(&first, 1, 43);
    assert(a && b && c);
    assert(runtime_peers_slot(a) == 0 && runtime_peers_slot(b) == 0 && runtime_peers_slot(c) == 1);
    assert(a->owner == &first && b->owner == &second && c->owner == &first);
    assert(first.occupied == 2 && second.occupied == 1);
    assert(runtime_peers_take_session_id(&first) == 1);
    assert(runtime_peers_take_session_id(&second) == 1);
    runtime_peers_release(a);
    assert(first.occupied == 1 && second.occupied == 1);
    assert(!a->owner);
    assert(runtime_peers_attach(&first, 0, 44) == a);
    assert(a->owner == &first && runtime_peers_slot(a) == 0);
    runtime_peers_release(b);
    runtime_peers_release(b);
    assert(first.occupied == 2 && !second.occupied);
    runtime_peers_dispose(&second);
    assert(runtime_peers_take_session_id(&first) == 2);
    runtime_peers_release(c);
    runtime_peers_release(a);
    assert(!first.occupied && !first.scan_end);
    runtime_peers_dispose(&first);
}

int main(void) {
    independent_tables();
    RuntimePeers peers = {0};
    assert(!runtime_peers_init(&peers, 0));
    assert(!runtime_peers_init(&peers, CONNECTION_MAX + 1));
    assert(runtime_peers_init(&peers, SLOTS));
    assert(!runtime_peers_init(&peers, SLOTS));
    assert(!runtime_peers_at(&peers, -1) && !runtime_peers_at(&peers, SLOTS));
    assert(!runtime_peers_attach(&peers, -1, 0));
    assert(!runtime_peers_attach(&peers, SLOTS, 0));
    assert(!runtime_peers_attach(&peers, 0, RUNTIME_SOCKET_INVALID));
    check_table(&peers, 0);
    for (unsigned mask = 0; mask < (1u << SLOTS); mask++) {
        reuse(&peers, mask);
    }
    trim_during_scan(&peers);
    session_ids(&peers);
    runtime_peers_dispose(&peers);
    assert(!runtime_peers_session_available(&peers));
    assert(!runtime_peers_take_session_id(&peers));
    assert(!peers.slots && !peers.capacity && !runtime_peers_at(&peers, 0));
    puts("PASS: runtime slot bounds, holes, nested traversal, tail release and reuse");
    return 0;
}
