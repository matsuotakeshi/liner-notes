"""Cleanup for test connections whose shutdown order matters."""

from contextlib import ExitStack, closing, contextmanager


def close_in_order(connections):
    """Attempt every close in the supplied order, propagating cleanup errors."""
    with ExitStack() as pending:
        _schedule_closes(pending, connections)


def _schedule_closes(pending, connections):
    for connection in reversed(connections):
        pending.callback(connection.close)


@contextmanager
def _connection_group():
    clients = []
    # Keep the stack around setup so a cleanup error retains the original exception.
    with ExitStack() as pending:
        try:
            yield clients
        finally:
            _schedule_closes(pending, clients)


@contextmanager
def tracked_connections():
    """Register each opened connection immediately, then close them in registration order."""
    with _connection_group() as clients:

        def track(client):
            clients.append(client)
            return client

        yield track


@contextmanager
def station_client(server, factory):
    """Own a single connection and its server, including connection failure."""
    with closing(server), closing(factory(server.port)) as client:
        yield client


@contextmanager
def connected_clients(factory, port, count):
    """Open a group before login and close even a partially connected group in order."""
    with _connection_group() as clients:
        for _ in range(count):
            clients.append(factory(port))
        yield clients


def reconnect_client(clients, current, factory, port):
    """Drop the old connection before opening its replacement in the same position."""
    position = next(i for i, client in enumerate(clients) if client is current)
    clients.pop(position).close()
    replacement = factory(port)
    clients.insert(position, replacement)
    return replacement
