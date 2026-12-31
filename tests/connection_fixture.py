"""Cleanup for test connections whose shutdown order matters."""

from contextlib import ExitStack, contextmanager


def close_in_order(connections):
    """Attempt every close in the supplied order, propagating cleanup errors."""
    with ExitStack() as pending:
        for connection in reversed(connections):
            pending.callback(connection.close)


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
