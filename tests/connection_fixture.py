"""Cleanup for test connections whose shutdown order matters."""

from contextlib import ExitStack, closing, contextmanager


def close_in_order(connections):
    """Attempt every close in the supplied order, propagating cleanup errors."""
    with ExitStack() as pending:
        for connection in reversed(connections):
            pending.callback(connection.close)


@contextmanager
def station_client(server, factory):
    """Own a single connection and its server, including connection failure."""
    with closing(server), closing(factory(server.port)) as client:
        yield client


@contextmanager
def connected_clients(factory, port, count):
    """Open a group before login and close even a partially connected group in order."""
    clients = []
    try:
        for _ in range(count):
            clients.append(factory(port))
        yield clients
    finally:
        close_in_order(clients)


def reconnect_client(clients, current, factory, port):
    """Drop the old connection before opening its replacement in the same position."""
    position = next(i for i, client in enumerate(clients) if client is current)
    clients.pop(position).close()
    replacement = factory(port)
    clients.insert(position, replacement)
    return replacement
