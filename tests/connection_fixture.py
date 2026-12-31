"""Cleanup for test connections whose shutdown order matters."""

from contextlib import ExitStack


def close_in_order(connections):
    """Attempt every close in the supplied order, propagating cleanup errors."""
    with ExitStack() as pending:
        for connection in reversed(connections):
            pending.callback(connection.close)
