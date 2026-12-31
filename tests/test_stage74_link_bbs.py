"""Signed checkpoints catch up a real BBS, including a missing withdrawn parent."""

import asyncio
import sys
import tempfile
from pathlib import Path

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT))
from link_fixture import (
    board_origins,
    link_reader,
    link_station,
    register_link_member,
    station_keys,
    station_stores,
)
from link_bbs import apply_pending


async def register_connector(binary, p):
    await register_link_member(binary, p)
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
        item['parent'] == 1 and item['state'] == 'HIDDEN' and not item['body'] and not item['title']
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


async def _check_checkpoint_sync(p, reader, core):
    keys, ids = station_keys(2)
    board = 'a' * 64
    origins = board_origins(keys, ids, board)
    with station_stores(p, keys, ids, origins) as open_store:
        source = open_store('a', 0)
        replica = open_store('b', 1)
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


async def run(binary, p):
    await register_connector(binary, p)
    async with (
        link_station(binary, p, 'link') as (server, core),
        link_reader(server.port) as reader,
    ):
        await _check_checkpoint_sync(p, reader, core)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        asyncio.run(run(str(Path(sys.argv[1]).resolve()), Path(tmp)))
