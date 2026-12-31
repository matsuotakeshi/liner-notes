"""Accounts, identities and one-board peer lists for local link tests."""

from contextlib import AsyncExitStack, asynccontextmanager, closing, contextmanager

from connection_fixture import close_in_order
from link_store import Ed25519PrivateKey, Store, identity, public_bytes


def station_keys(count):
    keys = [Ed25519PrivateKey.generate() for _ in range(count)]
    ids = [identity(k.public_key()) for k in keys]
    return keys, ids


def board_origins(keys, ids, board):
    return {
        n: {'public': public_bytes(k.public_key()), 'boards': {board}} for n, k in zip(ids, keys)
    }


def other_stations(origins, local_id):
    return {n: v for n, v in origins.items() if n != local_id}


def open_station_store(path, keys, ids, origins, index, **options):
    """Open one local database, excluding its own identity from the forwarding peers."""
    peers = other_stations(origins, ids[index])
    return Store(path, keys[index], origins, peers, **options)


@contextmanager
def station_stores(root, keys, ids, origins):
    """Open stores as each peer comes online. Close only those successfully opened."""
    stores = []

    def open_store(name, index, **options):
        store = open_station_store(root / name, keys, ids, origins, index, **options)
        stores.append(store)
        return store

    try:
        yield open_store
    finally:
        close_in_order(stores)


def relay_batches(stores, edges, *, reverse=False, check_duplicates=False):
    """Optionally reverse each batch or verify a second delivery before advancing the cursor."""
    for source, target in edges:
        sender, receiver = stores[source], stores[target]
        events, cursor = sender.batch(receiver.node, receiver.cursor(sender.node))
        for event in reversed(events) if reverse else events:
            receiver.accept(event, sender.node)
            if check_duplicates:
                assert receiver.accept(event, sender.node) is False
        receiver.acknowledge(sender.node, cursor)


async def sync_board_round(
    stores, cores, board, edges, *, local_board, reverse=False, check_duplicates=False
):
    """Export all stations before delivering any batch, then apply each station's inbox."""
    from link_bbs import apply_pending, export_board

    for store, core in zip(stores, cores):
        await export_board(store, core, board, local_board)
    relay_batches(stores, edges, reverse=reverse, check_duplicates=check_duplicates)
    for store, core in zip(stores, cores):
        await apply_pending(store, core, {board: local_board})


def _stop_running_station(server):
    if server.proc.poll() is None:
        server.close()


async def close_link_stations(cores, servers, stores, *, clients):
    """Disconnect readers, links, runtimes and then stores, even if one close fails."""
    async with AsyncExitStack() as pending:
        # Unwind each group in connection order. Check liveness only after logout.
        pending.callback(close_in_order, stores)
        for server in reversed(servers):
            pending.callback(_stop_running_station, server)
        for core in reversed(cores):
            pending.push_async_callback(core.close)
        for client in reversed(clients):
            pending.push_async_callback(client.close)


@asynccontextmanager
async def link_connector(port, directory, login):
    """Close a connected Core even when a second client fails to open or close."""
    from link_bbs import Core

    config = dict(port=port, login=login, password_file=str(directory / 'secret'))
    core = await Core(config).open()
    try:
        yield core
    finally:
        await core.close()


@asynccontextmanager
async def link_station(binary, directory, login):
    """Keep the local BBS alive until its dedicated connector has closed."""
    from test_board import Server

    server = Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        telnet=True,
        options=['--link-accounts', str(directory / 'accounts')],
    )
    with closing(server):
        async with link_connector(server.port, directory, login) as core:
            yield server, core


@asynccontextmanager
async def link_reader(port):
    from webui.bridge import Bridge

    client = await Bridge('127.0.0.1', port).open()
    try:
        yield client
    finally:
        await client.close()


async def seed_link_members(binary, directory, names, password, *, command):
    # Store-only tests also import this module without the web connector.
    from test_board import Server

    with closing(
        Server(binary, directory / 'notes', members=directory / 'members', telnet=True)
    ) as seed:
        for name in names:
            async with link_reader(seed.port) as client:
                await command(client, 'REGISTER ' + name)
                await command(client, password)


async def register_link_member(binary, directory):
    await seed_link_members(
        binary,
        directory,
        ('link',),
        'link-test-password',
        command=lambda client, text: client.command(text),
    )


async def register_local_user(server, users):
    """Track the session for cleanup even when registration fails."""
    from webui.bridge import Bridge

    user = await Bridge('127.0.0.1', server.port).open()
    users.append(user)
    await user.command('REGISTER alice')
    await user.command('user-test-password')
    return user


async def register_connector(binary, directory):
    await register_link_member(binary, directory)
    (directory / 'accounts').write_text('1 1\n')
    (directory / 'secret').write_text('link-test-password\n')
    (directory / 'secret').chmod(0o600)
