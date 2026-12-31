"""Two-reader setup and byte snapshots for tests that reopen the same journals."""

import pathlib

from test_board import Server
from test_members import auth
from test_runtime import Client


def register_readers(binary, data, users, *, language=None):
    server = Server(binary, data, members=users, language=language)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        server.close()


def store_snapshot(data, users):
    return (
        data.read_bytes(),
        users.read_bytes(),
        pathlib.Path(str(data) + '.moderation').read_bytes(),
    )
