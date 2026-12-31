"""Two-reader setup and byte snapshots for tests that reopen the same journals."""

from contextlib import closing
import pathlib

from connection_fixture import connected_clients

from test_board import Server
from test_members import auth
from test_runtime import Client


def register_readers(binary, data, users, *, language=None):
    with closing(Server(binary, data, members=users, language=language)) as server:
        with connected_clients(Client, server.port, 2) as (alice, bob):
            auth(alice, 'alice', True)
            auth(bob, 'bob', True)


def prepare_reader_boards(binary, directory, write_catalog):
    """Register the two readers before enabling board permissions and admin access."""
    data = directory / 'data'
    users = directory / 'users'
    catalog = directory / 'boards'
    admins = directory / 'admins'
    register_readers(binary, data, users)
    write_catalog(catalog)
    admins.write_text('1\n')
    return data, users, dict(members=users, catalog=catalog, admins=admins)


def store_snapshot(data, users):
    return (
        data.read_bytes(),
        users.read_bytes(),
        pathlib.Path(str(data) + '.moderation').read_bytes(),
    )
