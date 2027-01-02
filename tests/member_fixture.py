"""Member setup for integration tests that supply their own server factory."""

from contextlib import closing
import time

from connection_fixture import connected_clients
from test_board import Server
from test_members import auth
from test_runtime import Client


def login_member(client, name, password, *, prompt=b"> "):
    """Start at the default menu prompt and return the reply after password entry."""
    client.until()
    client.cmd("LOGIN " + name, prompt)
    return client.cmd(password)


def login_with_hidden_notice(client, name, password, notice):
    """Menu login must not show the private notice before authentication."""
    assert notice not in client.until()
    assert notice not in client.cmd("LOGIN " + name, "> ")
    return client.cmd(password)


def retry_telnet_login(client, name, password, *, hidden_notices):
    """Neither locale may disclose the notice on a failed Telnet login."""
    denied = login_member(client, name, "wrong-password")
    for notice in hidden_notices:
        assert notice.encode() not in denied
    time.sleep(1.05)
    client.cmd("LOGIN " + name, b"> ")
    return client.cmd(password)


def check_other_member_notices(client, name, password, hidden_notices):
    """A second member on the same Telnet connection must not see the owner's reminders."""
    client.cmd('LOGOUT')
    time.sleep(1.05)
    client.cmd('LOGIN ' + name, b'> ')
    out = client.cmd(password)
    for notice in hidden_notices:
        assert notice.encode() not in out


def member_server_factory(
    binary, store, *, members, admins, database, vault=None, userlog_keep=None
):
    """Recheck the admin file on each start, including the first restart after registration."""

    def start():
        options = ['--database', str(database)] if database is not None else []
        if userlog_keep is not None:
            options.extend(['--userlog-keep', str(userlog_keep)])
        return Server(
            binary,
            store,
            members=members,
            vault=vault,
            language='en',
            admins=admins if admins.exists() else None,
            options=options,
        )

    return start


def register_raw_members(server, names):
    """Use a separate RAW connection per member and close it even on failure."""
    for name in names:
        with closing(Client(server.port)) as client:
            auth(client, name, True)


def register_in_order(server, names):
    """Register one account per connection in ID order. The caller owns the server."""
    register_raw_members(server, names)


def register_station_members(binary, data, members, names):
    """Own the server and each connection, including cleanup if a registration fails."""
    with closing(Server(binary, data, members=members)) as server:
        register_raw_members(server, names)


def register_mail_users(binary, data, members):
    names = ('alice', 'bob', 'carol')
    with closing(Server(binary, data, members=members)) as server:
        with connected_clients(Client, server.port, len(names)) as clients:
            for member_client, login in zip(clients, names):
                auth(member_client, login, True)


def register_alice(binary, board, users):
    """Seed one account, then close the registration connection before stopping the server."""
    register_station_members(binary, board, users, ('alice',))


def seed_admin_station(server, admins, names):
    """Register the first member as admin only after the supplied server stops."""
    with closing(server):
        register_in_order(server, names)
    admins.write_text('1\n')


def register_with_admin(start, admins, names, *, encoding='ascii'):
    """Register in order, one connection at a time. Member 1 becomes the administrator."""
    with closing(start()) as server:
        register_raw_members(server, names)
    admins.write_text('1\n', encoding=encoding)


def prepare_board_station(binary, root, *, sqlite, names):
    """Seed the board roles and return the store and restart factory."""
    store = root / 'notes'
    admins = root / 'admins'
    start = member_server_factory(
        binary,
        store,
        members=root / 'members',
        admins=admins,
        database=root / 'database.sqlite' if sqlite else None,
    )
    register_with_admin(start, admins, names)
    return store, start


def register_vault_pair(start, admins):
    """Open both sessions before registering Alice as member 1 and Bob as member 2."""
    with (
        closing(start()) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
    ):
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    admins.write_text('1\n', encoding='ascii')


def send_application_fields(client, until, *, real_name, address, sysop_note):
    """Fill the detailed form, leaving review, confirmation and authentication to each test."""
    fields = [
        real_name,
        "Kana",
        address,
        "012345",
        "2000-02-29",
        "X68000",
        "Handle",
        "Tokyo",
        "Coder",
        "Music",
        "https://example.org",
        "Contact",
        "Other BBS",
        sysop_note,
    ]
    for value in fields:
        until(client, b": ")
        client.send((value + "\n").encode())
