"""Three real BBS runtimes: ring/star, reply IDs, edits, withdrawals, replay."""

import asyncio
import hashlib
import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing
from pathlib import Path

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT))
from link_store import Store, Ed25519PrivateKey, identity, public_bytes
from link_bbs import Core, export_board, apply_pending
from webui.bridge import Bridge, response_data
from test_board import Server


def expect_recovery_failure(binary, directory, before):
    """A failed replay must not admit clients or append a second article."""
    notes = directory / 'notes'
    failed = subprocess.run(
        [
            binary,
            '--link-accounts',
            str(directory / 'accounts'),
            '--telnet',
            '0',
            str(notes),
            str(directory / 'members'),
        ],
        capture_output=True,
        timeout=30,
    )
    assert failed.returncode == 1 and b'link: configuration or recovery failed' in failed.stderr
    assert b'LISTEN ' not in failed.stdout and notes.read_bytes() == before


def check_recovery_order(binary, directory):
    """An inconsistent import stops startup before the next pending checkpoint."""
    notes = directory / 'notes'
    database = directory / 'notes.features.sqlite'
    before = notes.read_bytes()
    with closing(sqlite3.connect(database)) as db, db:
        (digest,) = db.execute('SELECT body_hash FROM link_articles WHERE local_id=3').fetchone()
        db.execute('UPDATE link_articles SET body_hash=? WHERE local_id=3', ('0' * 64,))
    expect_recovery_failure(binary, directory, before)
    with closing(sqlite3.connect(database)) as db, db:
        states = db.execute('SELECT local_id,done FROM link_articles ORDER BY local_id').fetchall()
        assert states == [(1, 1), (2, 1), (3, 0), (4, 0)], states
        db.execute('UPDATE link_articles SET body_hash=? WHERE local_id=3', (digest,))
        db.execute(
            'CREATE TRIGGER stop_receipt BEFORE UPDATE OF done ON link_articles '
            'WHEN new.local_id=4 AND new.done=1 '
            "BEGIN SELECT RAISE(ABORT,'receipt'); END"
        )
    expect_recovery_failure(binary, directory, before)
    with closing(sqlite3.connect(database)) as db, db:
        states = db.execute('SELECT local_id,done FROM link_articles ORDER BY local_id').fetchall()
        assert states == [(1, 1), (2, 1), (3, 1), (4, 0)], states
        db.execute('DROP TRIGGER stop_receipt')


async def check_replication(users, post, sync):
    ring = [(0, 1), (1, 2), (2, 0)]
    star = [(0, 1), (1, 0), (0, 2), (2, 0)]
    await post(users[0], 'first', 'shared body')
    await sync(ring)
    for user in users:
        r = await user.command('READ 1')
        assert response_data(r['text'])['article']['body'] == 'shared body\r\n', r
    await post(users[1], 'reply', 'reply body', 1)
    await sync(star)
    for user in users:
        r = await user.command('READ 2')
        assert response_data(r['text'])['article']['parent'] == 1, r
    r = await users[0].command('RETITLE 1 renamed')
    assert 'RETITLED' in r['text'], r
    await sync(ring)
    for user in users:
        assert (
            response_data((await user.command('READ 1'))['text'])['article']['title'] == 'renamed'
        )
    await users[0].command('WITHDRAW 1 CONFIRM')
    await sync(star)
    for user in users:
        assert 'WITHDRAWN 1' in (await user.command('READ 1'))['text']
    for user in users:
        assert 'HIDDEN 2 PARENT 1' in (await user.command('READ 2'))['text']
    await post(users[0], 'maximum', '\n'.join(['x' * 4094] * 64))
    await sync(ring)
    for user in users:
        assert (
            len(response_data((await user.command('READ 3'))['text'])['article']['body'].encode())
            == 262144
        )


async def check_idempotent_replay(dirs, stores, cores, board):
    # Replaying every signed event never appends another local article.
    for i in (1, 2):
        before = (dirs[i] / 'notes').stat().st_size
        with stores[i].db:
            stores[i].db.execute('UPDATE events SET applied=0')
        await apply_pending(stores[i], cores[i], {board: 1})
        assert (dirs[i] / 'notes').stat().st_size == before


async def apply_checkpoint_and_local_post(cores, ids, post):
    # Exercise the authenticated connector independently of peer synchronization.
    # Remote articles must not use the connector account's single local post.
    await cores[2].select(1)
    remote = dict(
        origin=ids[0],
        article='e' * 64,
        revision=1,
        created=0x100000001,
        kind='post',
        author='remote',
        title='remote title',
        body='original payload\r\n',
    )
    assert await cores[2].apply(remote, 3) == 4
    checkpoint = dict(remote, kind='checkpoint', title='latest title', revision=5)
    assert await cores[2].apply(checkpoint, 3) == 4
    await post(cores[2].bridge, 'local post', 'local payload')
    return remote, checkpoint


async def restart_after_interrupted_receipts(binary, dirs, users, cores, servers):
    for i in range(3):
        await users[i].close()
        await cores[i].close()
        servers[i].close()
        # Simulate interruption after applying a change but before its receipt.
        with closing(sqlite3.connect(str(dirs[i] / 'notes') + '.features.sqlite')) as db, db:
            db.execute('UPDATE link_articles SET done=0')
        if i == 2:
            check_recovery_order(binary, dirs[i])
        before = (dirs[i] / 'notes').stat().st_size
        servers[i] = Server(
            binary,
            dirs[i] / 'notes',
            members=dirs[i] / 'members',
            telnet=True,
            options=['--link-accounts', str(dirs[i] / 'accounts')],
        )
        assert (dirs[i] / 'notes').stat().st_size == before
        cores[i] = await Core(
            {'port': servers[i].port, 'login': 'link', 'password_file': str(dirs[i] / 'secret')}
        ).open()
        await cores[i].select(1)
        item = await cores[i].snapshot(3, True)
        assert item['id'] == 3 and len(item['body'].encode()) == 262144


async def check_recovered_articles(cores, dirs, ids, remote, checkpoint):
    item = await cores[2].snapshot(4, True)
    assert item['parent'] == 3 and item['created'] == remote['created']
    assert item['author'] == f'@{ids[0][:8]}:remote'
    assert item['title'] == checkpoint['title'] and item['body'] == remote['body']
    assert item['revision'] == 5
    with closing(sqlite3.connect(dirs[2] / 'notes.features.sqlite')) as db:
        assert db.execute('SELECT count(*) FROM link_articles WHERE done=1').fetchone() == (4,)
    print('PASS: ordered link recovery stops at mismatch and resumes after repair')
    print('PASS: failed link receipt retains earlier progress and resumes at restart')
    local = await cores[2].snapshot(5, True)
    assert local['author'] == 'link' and local['body'] == 'local payload\r\n'
    print('PASS: remote timestamp, checkpoint and independent local quota after restart')


async def check_migrated_snapshot(binary, p, dirs, stores, ids):
    # Offline migration must also stop the co-located test link store. Reading
    # an open SQLite WAL store can change its shared-memory file on Linux.
    stores[1].close()
    migrated = p / 'migrated'
    migration = subprocess.run(
        [
            sys.executable,
            str(ROOT / 'scripts/maintenance.py'),
            'db-migrate',
            '--structured',
            '--root',
            str(dirs[1]),
            '--board',
            'notes',
            '--members',
            'members',
            str(migrated),
        ],
        capture_output=True,
    )
    assert migration.returncode == 0, (migration.stdout, migration.stderr)
    restored = Server(
        binary,
        migrated / 'notes',
        members=migrated / 'members',
        telnet=True,
        options=[
            '--database-structured',
            str(migrated / 'liner.sqlite'),
            '--link-accounts',
            str(dirs[1] / 'accounts'),
        ],
    )
    probe = await Core(
        {'port': restored.port, 'login': 'link', 'password_file': str(dirs[1] / 'secret')}
    ).open()
    try:
        await probe.select(1)
        item = await probe.snapshot(3, True)
        assert item['origin'] == ids[0] and item['revision'] == 1 and len(item['body']) == 262144
    finally:
        await probe.close()
        restored.close()


async def register_connector(binary, directory):
    seed = Server(binary, directory / 'notes', members=directory / 'members', telnet=True)
    client = await Bridge('127.0.0.1', seed.port).open()
    await client.command('REGISTER link')
    await client.command('link-test-password')
    await client.close()
    seed.close()
    (directory / 'accounts').write_text('1 1\n')
    (directory / 'secret').write_text('link-test-password\n')
    (directory / 'secret').chmod(0o600)


async def check_uncommitted_intent(binary, dirs, cores, servers):
    # An intent without a committed article is removed, never mistaken for a
    # later local article that happens to receive the reserved next number.
    await cores[1].close()
    servers[1].close()
    with closing(sqlite3.connect(str(dirs[1] / 'notes') + '.features.sqlite')) as db, db:
        db.execute(
            "INSERT INTO link_articles SELECT board,origin,?,4,1,'P',author,alias,created,0,'uncommitted',body_hash,0,actor FROM link_articles WHERE local_id=3",
            ('f' * 64,),
        )
    servers[1] = Server(
        binary,
        dirs[1] / 'notes',
        members=dirs[1] / 'members',
        telnet=True,
        options=['--link-accounts', str(dirs[1] / 'accounts')],
    )
    with closing(sqlite3.connect(str(dirs[1] / 'notes') + '.features.sqlite')) as db, db:
        assert db.execute('SELECT count(*) FROM link_articles WHERE local_id=4').fetchone() == (
            0,
        )
    servers[1].close()


async def exercise(binary, p):
    servers = []
    cores = []
    users = []
    stores = []
    dirs = []
    board = hashlib.sha256(b'shared').hexdigest()
    keys = [Ed25519PrivateKey.generate() for _ in range(3)]
    ids = [identity(k.public_key()) for k in keys]
    origins = {
        n: {'public': public_bytes(k.public_key()), 'boards': {board}} for n, k in zip(ids, keys)
    }
    try:
        for i in range(3):
            d = p / str(i)
            d.mkdir()
            dirs.append(d)
            await register_connector(binary, d)
            server = Server(
                binary,
                d / 'notes',
                members=d / 'members',
                telnet=True,
                options=['--link-accounts', str(d / 'accounts')]
                + (['--max-user-posts', '1'] if i == 2 else []),
            )
            servers.append(server)
            core = await Core(
                {'port': server.port, 'login': 'link', 'password_file': str(d / 'secret')}
            ).open()
            cores.append(core)
            user = await Bridge('127.0.0.1', server.port).open()
            await user.command('REGISTER alice')
            await user.command('user-test-password')
            users.append(user)
            assert 'ERR link denied' in (await user.command('LINKSNAP 1'))['text']
            stores.append(
                Store(
                    d / 'link.sqlite',
                    keys[i],
                    origins,
                    {n: v for n, v in origins.items() if n != ids[i]},
                )
            )

        async def post(user, title, body, parent=0):
            await user.command(f'REPLY {parent} {title}' if parent else 'POST ' + title)
            async with user.lock:
                for line in body.split('\n'):
                    await user.literal(line)
            r = await user.command('.')
            assert 'SAVED ' in r['text'], r

        async def sync(edges):
            for _ in range(3):
                for store, core in zip(stores, cores):
                    await export_board(store, core, board, 1)
                for source, target in edges:
                    a, b = stores[source], stores[target]
                    events, cursor = a.batch(b.node, b.cursor(a.node))
                    for event in events:
                        b.accept(event, a.node)
                    b.acknowledge(a.node, cursor)
                for store, core in zip(stores, cores):
                    await apply_pending(store, core, {board: 1})

        await check_replication(users, post, sync)
        await check_idempotent_replay(dirs, stores, cores, board)
        remote, checkpoint = await apply_checkpoint_and_local_post(cores, ids, post)
        await restart_after_interrupted_receipts(binary, dirs, users, cores, servers)
        await check_recovered_articles(cores, dirs, ids, remote, checkpoint)

        await check_uncommitted_intent(binary, dirs, cores, servers)

        await check_migrated_snapshot(binary, p, dirs, stores, ids)
        print(
            'PASS three real BBS links: ring/star, origin author, reply mapping, retitle, withdraw, 256KiB payload, replay, restart, interrupted intent recovery, unauthorized-account refusal'
        )
    finally:
        for user in users:
            await user.close()
        for core in cores:
            await core.close()
        for server in servers:
            if server.proc.poll() is None:
                server.close()
        for store in stores:
            store.close()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='link73-') as tmp:
        asyncio.run(exercise(str(Path(sys.argv[1]).resolve()), Path(tmp)))
