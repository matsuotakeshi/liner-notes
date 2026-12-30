"""Signed checkpoints catch up a real BBS, including a missing withdrawn parent."""

import asyncio
import sys
import tempfile
from pathlib import Path

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT))
from test_board import Server
from webui.bridge import Bridge
from link_store import Store, Ed25519PrivateKey, identity, public_bytes
from link_bbs import Core, apply_pending


async def register_connector(binary, p):
    server = Server(binary, p / 'notes', members=p / 'members', telnet=True)
    reader = await Bridge('127.0.0.1', server.port).open()
    await reader.command('REGISTER link')
    await reader.command('link-test-password')
    await reader.close()
    server.close()
    (p / 'accounts').write_text('1 1\n')
    (p / 'secret').write_text('link-test-password\n')


def publish_withdrawal_and_reply(source, ids, board):
    event = dict(
        version=1,
        origin=ids[0],
        board=board,
        article='1' * 64,
        parent=None,
        revision=1,
        kind='post',
        author='alice',
        title='parent',
        body='old secret',
        created=1,
    )
    source.accept(source.sign(event))
    source.accept(source.sign(dict(event, kind='withdraw', revision=2, body='', title='')))
    reply = dict(
        event,
        article='2' * 64,
        parent=dict(origin=ids[0], article=event['article']),
        title='reply',
        body='surviving reply',
    )
    source.accept(source.sign(reply))
    source.make_checkpoints()
    source.compact()
    return reply


async def check_hidden_reply(sync, reader, core, p):
    await sync()
    assert 'WITHDRAWN 1' in (await reader.command('READ 1'))['text']
    assert 'HIDDEN 2 PARENT 1' in (await reader.command('READ 2'))['text']
    await core.select(1)
    item = await core.snapshot(2, True)
    assert (
        item['parent'] == 1
        and item['state'] == 'HIDDEN'
        and not item['body']
        and not item['title']
    ), item
    assert b'old secret' not in (p / 'notes').read_bytes()


async def check_retitle_after_bootstrap(source, reply, sync, reader, core, ids):
    source.accept(
        source.sign(dict(reply, kind='title', revision=3, title='edited after bootstrap', body=''))
    )
    await sync()
    source.make_checkpoints()
    await sync()
    assert 'HIDDEN 2 PARENT 1' in (await reader.command('READ 2'))['text']
    await core.select(1)
    assert await core.lookup(ids[0], reply['article']) == (2, 4)
    assert len(await core.page(1)) == 2
    assert not await core.page(3)


async def check_idempotent_replay(p, replica, core, board):
    before = (p / 'notes').stat().st_size
    with replica.db:
        replica.db.execute('UPDATE events SET applied=0')
    await apply_pending(replica, core, {board: 1})
    assert (p / 'notes').stat().st_size == before


async def run(binary, p):
    await register_connector(binary, p)
    server = Server(
        binary,
        p / 'notes',
        members=p / 'members',
        telnet=True,
        options=['--link-accounts', str(p / 'accounts')],
    )
    core = await Core(dict(port=server.port, login='link', password_file=str(p / 'secret'))).open()
    reader = await Bridge('127.0.0.1', server.port).open()
    keys = [Ed25519PrivateKey.generate() for _ in range(2)]
    ids = [identity(key.public_key()) for key in keys]
    board = 'a' * 64
    origins = {
        node: dict(public=public_bytes(key.public_key()), boards={board}) for node, key in zip(ids, keys)
    }
    source = Store(p / 'a', keys[0], origins, {ids[1]: origins[ids[1]]})
    replica = Store(p / 'b', keys[1], origins, {ids[0]: origins[ids[0]]})
    try:
        reply = publish_withdrawal_and_reply(source, ids, board)

        async def sync():
            rows, cursor = source.batch(ids[1], replica.cursor(ids[0]))
            for row in rows:
                replica.accept(row, ids[0])
            replica.acknowledge(ids[0], cursor)
            for _ in range(3):
                await apply_pending(replica, core, {board: 1})

        await check_hidden_reply(sync, reader, core, p)
        await check_retitle_after_bootstrap(source, reply, sync, reader, core, ids)
        await check_idempotent_replay(p, replica, core, board)
        print(
            'PASS real BBS checkpoint bootstrap, withdrawn parent, title after bootstrap, replay and paged metadata'
        )
    finally:
        source.close()
        replica.close()
        await reader.close()
        await core.close()
        server.close()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        asyncio.run(run(str(Path(sys.argv[1]).resolve()), Path(tmp)))
