"""Origin authority, local moderation, delayed mixed-origin trees and HTTP.

All runtimes/listeners/databases are temporary and loopback-only. No home or
production server is contacted. Signatures use ephemeral Ed25519 keys.
"""

import asyncio
import hashlib
import json
import sys
import socket
import tempfile
from pathlib import Path

import aiohttp
from aiohttp import web
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT))
from link_store import Store, Ed25519PrivateKey, identity, public_bytes
from link_fixture import (
    board_origins,
    close_link_stations,
    other_stations,
    relay_batches,
    station_keys,
)
from link_bbs import Core, export_board, apply_pending
from link_maintenance import snapshot, bootstrap
from webui.bridge import Bridge, response_data
from webui.app import create_app
from test_board import Server


def start_moderated_station(binary, directory):
    return Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        catalog=directory / 'catalog',
        admins=directory / 'admins',
        telnet=True,
        options=['--link-accounts', str(directory / 'accounts')],
    )


def start_joining_station(binary, directory, source):
    return Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        catalog=source / 'catalog',
        telnet=True,
        options=['--link-accounts', str(directory / 'accounts')],
    )


async def command(client, text, expected=None):
    result = (await client.command(text))['text']
    if expected is not None:
        assert expected in result, (text, result)
    return result


async def seed_accounts(binary, directory, names, password):
    seed = Server(binary, directory / 'notes', members=directory / 'members', telnet=True)
    for name in names:
        b = await Bridge('127.0.0.1', seed.port).open()
        await command(b, 'REGISTER ' + name)
        await command(b, password)
        await b.close()
    seed.close()


async def prepare_moderated_station(binary, directory, password):
    names = ('link', 'admin', 'sigop', 'alice', 'other')
    await seed_accounts(binary, directory, names, password)
    (directory / 'admins').write_text('2\n')
    (directory / 'catalog').write_text('1|0|all|member|Forum\n2|1|all|member|Shared\n')
    (directory / 'accounts').write_text('2 1\n')
    (directory / 'secret').write_text(password + '\n')
    (directory / 'secret').chmod(0o600)


async def prepare_joining_station(binary, directory, password):
    await seed_accounts(binary, directory, ('link',), password)
    (directory / 'accounts').write_text('2 1\n')
    (directory / 'secret').write_text(password + '\n')


async def open_link_core(server, directory):
    return await Core(
        dict(port=server.port, login='link', password_file=str(directory / 'secret'))
    ).open()


async def submit_article(author, title, parent):
    await command(author, f'REPLY {parent} {title}' if parent else 'POST ' + title, 'EDIT ')
    async with author.lock:
        await author.literal(title + '-body')
    text = await command(author, '.', 'SAVED ')
    import re

    return int(re.search(r'SAVED (\d+)', text)[1])


async def sync_round(stores, cores, board, edges, *, reverse):
    for store, core in zip(stores, cores):
        await export_board(store, core, board, 2)
    relay_batches(stores, edges, reverse=reverse, check_duplicates=True)
    for store, core in zip(stores, cores):
        await apply_pending(store, core, {board: 2})


async def seed_mixed_origin_tree(post, sync, ring, star):
    assert await post(0, 'needle-root') == 1
    await sync(ring)
    assert await post(1, 'needle-child', 1) == 2
    await sync(star)
    assert await post(2, 'needle-grandchild', 2) == 3
    await sync(ring)


def local_event_count_row(store, origin):
    return store.db.execute('SELECT count(*) FROM events WHERE origin=?', (origin,)).fetchone()


async def connect_participants(server, connect, group):
    for name in ('sigop', 'alice', 'other'):
        group[name] = await connect(server, name)


async def add_moderated_clients(server, connect, clients):
    admin = await connect(server, 'admin')
    await command(admin, 'SIGOP 1 3', 'SIGOP SET')
    group = {'admin': admin}
    clients.append(group)
    await connect_participants(server, connect, group)


async def check_local_moderation(clients, stores, ids, sync, star, concealed):
    for i in range(3):
        await command(clients[i]['other'], 'WITHDRAW 1 CONFIRM', 'ERR article owner')
        await command(clients[i]['other'], 'HIDE 1', 'ERR admin required')
    # Origin-based authority survives a local author rename.
    await command(clients[1]['admin'], 'AUTHOR 1 2 CONFIRM', 'AUTHOR')
    for role in ('admin', 'sigop'):
        await command(clients[1][role], 'WITHDRAW 1 CONFIRM', 'ERR imported article; use HIDE')
    await command(clients[1]['sigop'], 'HIDE 1', 'HIDDEN SAVED 1')
    before = local_event_count_row(stores[1], ids[1])
    await sync(star)
    assert local_event_count_row(stores[1], ids[1]) == before
    await concealed(1, (1, 2, 3))


async def restart_moderated_station(
    binary, directories, clients, cores, servers, connect, concealed
):
    # Persist local-only moderation across an unclean runtime restart.
    for client in clients[1].values():
        await client.close()
    await cores[1].close()
    servers[1].close(crash=True)
    d = directories[1]
    servers[1] = start_moderated_station(binary, d)
    cores[1] = await open_link_core(servers[1], d)
    # Reconnect without granting SIGOP again so the restart checks persistence.
    group = {'admin': await connect(servers[1], 'admin')}
    await connect_participants(servers[1], connect, group)
    clients[1] = group
    await concealed(1, (1, 2, 3))


async def check_late_reply(clients, post, sync, ring, concealed):
    for i in (0, 2):
        assert response_data(await command(clients[i]['alice'], 'READ 3'))['article']['parent'] == 2
    # A reply arriving below a locally hidden parent must still be stored.
    assert await post(0, 'needle-late', 3) == 4
    await sync(ring)
    await concealed(1, (4,))
    await command(clients[1]['admin'], 'RESTORE 1', 'RESTORED 1')
    assert response_data(await command(clients[1]['alice'], 'READ 4'))['article']['parent'] == 3


async def check_http_withdrawal(root, servers, clients, sync, star, password):
    # HTTP uses the same core decision, including the administrator view.
    listener = socket.socket()
    listener.bind(('127.0.0.1', 0))
    port = listener.getsockname()[1]
    origin = f'http://127.0.0.1:{port}'
    app = create_app(
        {
            'web': {
                'origin': origin,
                'secure_cookies': False,
                'spool': str(root / 'spool'),
                'messages': str(ROOT / 'webui/messages'),
            },
            'bbs': {'host': '127.0.0.1', 'port': servers[1].port, 'telnet': True},
        }
    )
    runner = web.AppRunner(app)
    await runner.setup()
    site = web.SockSite(runner, listener)
    await site.start()
    try:
        async with aiohttp.ClientSession(
            cookie_jar=aiohttp.CookieJar(unsafe=True), headers={'Origin': origin}
        ) as http:
            base = f'http://127.0.0.1:{port}/notes/api/'

            async def request(route, payload):
                async with http.post(base + route, json=payload) as r:
                    assert r.status == 200, await r.text()
                    data = await r.json()
                    http.headers['X-CSRF-Token'] = data['csrf']
                    return data

            await request('session', {})
            await request('auth', dict(login='other', password=password))
            await request('input', dict(line='BOARD 2'))
            visible = await request('query', dict(kind='read', id=3))
            assert visible['data']['article']['title'] == 'needle-grandchild'
            # Withdrawal by inherited origin SIGOP propagates to every node.
            await command(clients[0]['sigop'], 'WITHDRAW 1 CONFIRM', 'WITHDRAW SAVED 1')
            await sync(star, reverse=True)
            for payload in (dict(kind='read', id=3), dict(kind='notes')):
                result = await request('query', payload)
                assert 'needle' not in json.dumps(result['data']) and not result['data'].get(
                    'article'
                ), result
            result = await request('input', dict(line='FIND ALL * needle'))
            assert 'needle-' not in json.dumps(result['data']), result
    finally:
        await runner.cleanup()


async def check_withdrawal_authority(clients, sync, ring, concealed, post):
    for i in range(3):
        await concealed(i, (1, 2, 3, 4))
        await command(clients[i]['admin'], 'RESTORE 1', 'ERR article withdrawn')
        # A child-local restoration cannot override its withdrawn ancestor.
        await command(clients[i]['admin'], 'RESTORE 3', 'RESTORED 3')
        await concealed(i, (3,))
        await command(clients[i]['admin'], 'INSPECT 3', 'needle-grandchild-body')
    # Local author and origin administrator retain their own authority.
    for role in ('alice', 'admin'):
        number = await post(0, 'withdraw-test-' + role)
        await sync(ring)
        await command(clients[0][role], f'WITHDRAW {number} CONFIRM', 'WITHDRAW SAVED')
        await sync(ring)
        for i in range(3):
            await command(clients[i]['other'], f'READ {number}', 'WITHDRAWN')


async def prepare_checkpoints(stores, ids, sync, star):
    # Long-disconnected/new participant: reversed signed checkpoints, old
    # replay, missing parents, durable deferred events, and local restart.
    old_events = [json.loads(row[0]) for row in stores[0].db.execute('SELECT envelope FROM events')]
    foreign = next(e['event'] for e in old_events if e['event']['origin'] == ids[0])
    try:
        stores[1].sign(dict(foreign, kind='withdraw', revision=99, title='', body=''))
    except ValueError as error:
        assert 'impersonate' in str(error)
    else:
        raise AssertionError('receiver signed a forged origin withdrawal')
    for store in stores:
        store.make_checkpoints()
    await sync(star)
    for store in stores:
        store.compact()
    return old_events


async def check_parent_mapping(cores, items, ids, board):
    # Original identities and all four parent relationships survive,
    # although arrival order may assign different *local* IDs.
    by_key = {(item['origin'], item['article']): item for item in items}
    source_items = await cores[0].page(1)
    from link_bbs import article_key

    source_identity = {
        item['id']: (ids[0], article_key(ids[0], board, item['id']))
        if item['origin'] == '-'
        else (item['origin'], item['article'])
        for item in source_items
    }
    for item in source_items:
        copied = by_key[source_identity[item['id']]]
        assert copied['parent'] == (
            by_key[source_identity[item['parent']]]['id'] if item['parent'] else 0
        )


async def _check_replayed_state(fresh, probe, board, old_events, ids):
    for _ in range(8):
        await apply_pending(fresh, probe, {board: 2})
    assert fresh.db.execute('SELECT count(*) FROM events WHERE applied=0').fetchone() == (0,), list(
        fresh.db.execute('SELECT * FROM retry')
    )
    for envelope in old_events:
        assert fresh.accept(envelope, ids[0]) is False
    await probe.select(2)
    items = await probe.page(1)
    assert len(items) == 6, items
    assert all(item['state'] != 'LIVE' and not item['title'] for item in items), items
    return items


async def _check_concealed_commands(client, numbers):
    """Check direct requests, lists, search and new-message views as an ordinary reader."""
    for number in numbers:
        text = await command(client, f'READ {number}')
        assert 'ARTICLE ' not in text and 'needle' not in text, text
        assert not response_data(text).get('article'), text
        await command(client, f'REPLY {number} forbidden', 'ERR article hidden')
        await command(client, f'GET {number}', 'ERR no article')
    for query in (
        'LIST',
        'NOTES',
        'TREE 1',
        'SEARCH needle',
        'FIND HERE * needle',
        'FIND SUBTREE * needle',
        'FIND ALL * needle',
        'UNREAD',
        'NEWS ALL 2000-01-01',
    ):
        text = await command(client, query)
        assert 'needle-' not in text, (query, text)


async def check_snapshot_replay(
    binary, directory, *, source_dir, source_store, cores, board, origins, ids, old_events
):
    key = Ed25519PrivateKey.generate()
    node = identity(key.public_key())
    new_origins = dict(
        origins, **{node: dict(public=public_bytes(key.public_key()), boards={board})}
    )
    fresh = Store(directory / 'link.sqlite', key, new_origins, origins)
    new_server = start_joining_station(binary, directory, source_dir)
    probe = await open_link_core(new_server, directory)
    try:
        envelopes = [
            json.loads(row[0])
            for row in source_store.db.execute('SELECT envelope FROM events ORDER BY seq')
        ]
        for envelope in reversed(envelopes):
            fresh.accept(envelope, ids[0])
        # Exercise the actual portable snapshot importer, retaining the
        # reversed arrival order and resetting application receipts.
        assert snapshot(fresh, directory / 'snapshot') == 6
        fresh.close()
        assert (
            bootstrap(directory / 'snapshot', directory / 'boot.sqlite', key, new_origins, origins)
            == 6
        )
        fresh = Store(directory / 'boot.sqlite', key, new_origins, origins)
        await apply_pending(fresh, probe, {board: 2})
        await probe.close()
        new_server.close()
        fresh.close()
        fresh = Store(directory / 'boot.sqlite', key, new_origins, origins)
        new_server = start_joining_station(binary, directory, source_dir)
        probe = await open_link_core(new_server, directory)
        items = await _check_replayed_state(fresh, probe, board, old_events, ids)
        await check_parent_mapping(cores, items, ids, board)
    finally:
        await probe.close()
        new_server.close()
        fresh.close()


async def exercise(binary, root):
    password = 'visibility-test-password'
    keys, ids = station_keys(3)
    board = hashlib.sha256(b'visibility-board').hexdigest()
    origins = board_origins(keys, ids, board)
    servers, cores, clients, stores, directories = [], [], [], [], []
    ring = [(0, 1), (1, 2), (2, 0)]
    star = [(0, 1), (1, 0), (0, 2), (2, 0)]

    async def connect(server, name):
        b = await Bridge('127.0.0.1', server.port).open()
        await command(b, 'LOGIN ' + name)
        await command(b, password)
        await command(b, 'BOARD 2', 'BOARD 2')
        return b

    async def post(node, title, parent=0):
        return await submit_article(clients[node]['alice'], title, parent)

    async def sync(edges, reverse=False):
        for _ in range(5):
            await sync_round(stores, cores, board, edges, reverse=reverse)

    async def concealed(node, numbers):
        await _check_concealed_commands(clients[node]['other'], numbers)
        await cores[node].select(2)
        for number in numbers:
            item = await cores[node].snapshot(number, True)
            assert item['state'] != 'LIVE' and not item['title'] and not item['body'], item

    try:
        for i in range(3):
            d = root / str(i)
            d.mkdir()
            directories.append(d)
            await prepare_moderated_station(binary, d, password)
            server = start_moderated_station(binary, d)
            servers.append(server)
            await add_moderated_clients(server, connect, clients)
            cores.append(await open_link_core(server, d))
            stores.append(
                Store(
                    d / 'link.sqlite',
                    keys[i],
                    origins,
                    other_stations(origins, ids[i]),
                )
            )

        await seed_mixed_origin_tree(post, sync, ring, star)
        await check_local_moderation(clients, stores, ids, sync, star, concealed)
        await restart_moderated_station(
            binary, directories, clients, cores, servers, connect, concealed
        )
        await check_late_reply(clients, post, sync, ring, concealed)

        await check_http_withdrawal(root, servers, clients, sync, star, password)
        await check_withdrawal_authority(clients, sync, ring, concealed, post)

        old_events = await prepare_checkpoints(stores, ids, sync, star)
        d = root / 'new'
        d.mkdir()
        await prepare_joining_station(binary, d, password)
        await check_snapshot_replay(
            binary,
            d,
            source_dir=directories[0],
            source_store=stores[0],
            cores=cores,
            board=board,
            origins=origins,
            ids=ids,
            old_events=old_events,
        )
        print(
            'PASS mixed-origin 4-level star/ring; origin author/admin/inherited SIGOP; receiver local hide; HTTP redaction; delayed reply; reversed checkpoints; replay and restart'
        )
    finally:
        for group in clients:
            for b in group.values():
                await b.close()
        await close_link_stations(cores, servers, stores)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='shared-visibility-') as tmp:
        asyncio.run(exercise(str(Path(sys.argv[1]).resolve()), Path(tmp)))
