"""Three-node ring/star relay, signatures, replay/restart and board isolation."""

import asyncio
import copy
import hashlib
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from link_store import Store, Ed25519PrivateKey, identity, public_bytes
from cryptography.exceptions import InvalidSignature
from link_bbs import Core, export_board
from unittest.mock import AsyncMock


class Links(unittest.TestCase):
    def test_snapshot_preserves_length_framed_body(self):
        core = Core({})
        body = '運用メモ\r\nLINK END\r\nnext line\r\n'
        header = f'LINK ITEM 1 0 1 LIVE - - 0\r\nAUTHOR alice\r\nTITLE note\r\nBODY {len(body.encode())}\r\n'
        core.bridge = AsyncMock()
        core.bridge.command.side_effect = [{'text': header + body}, {'text': 'LINK END\r\n'}]
        self.assertEqual(asyncio.run(core.snapshot(1, True))['body'], body)
        self.assertIsNone(asyncio.run(core.snapshot(2, True)))

    def test_export_checks_body_snapshot_identity_and_state(self):
        row = dict(
            id=1,
            parent=0,
            created=1,
            state='LIVE',
            origin='-',
            article='-',
            revision=0,
            author='alice',
            title='article',
            body='',
        )
        key = Ed25519PrivateKey.generate()
        node = identity(key.public_key())
        board = 'a' * 64
        origins = {node: {'public': public_bytes(key.public_key()), 'boards': {board}}}
        for fresh, expected in [
            (None, 0),
            (dict(row, id=2, body='later'), 0),
            (dict(row, state='HIDDEN'), 0),
            (dict(row, origin='b' * 64, body='forwarded'), 0),
            (dict(row, state='WITHDRAWN'), 2),
        ]:
            with self.subTest(fresh=fresh), tempfile.TemporaryDirectory() as tmp:
                core = AsyncMock()
                core.page.return_value = [row]
                core.snapshot.return_value = fresh
                store = Store(Path(tmp) / 'db', key, origins, {})
                try:
                    self.assertEqual(
                        asyncio.run(export_board(store, core, board, 1, budget=1)), expected
                    )
                    rows = store.pending()
                    self.assertEqual(len(rows), expected)
                    if expected:
                        self.assertEqual([event['kind'] for _, event in rows], ['post', 'withdraw'])
                        self.assertEqual(rows[0][1]['body'], '[Article withdrawn at origin]\r\n')
                finally:
                    store.close()

    def test_batch_reads_only_returned_payloads(self):
        key = Ed25519PrivateKey.generate()
        node = identity(key.public_key())
        peer = 'c' * 64
        origins = {node: {'public': public_bytes(key.public_key()), 'boards': {'a' * 64, 'b' * 64}}}
        with tempfile.TemporaryDirectory() as tmp:
            store = Store(Path(tmp) / 'db', key, origins, {peer: {'boards': {'b' * 64}}})
            try:
                for i, b in enumerate('ababb', 1):
                    event = dict(
                        version=1,
                        origin=node,
                        board=b * 64,
                        article=f'{i:064x}',
                        parent=None,
                        revision=1,
                        kind='post',
                        author='alice',
                        title='note',
                        body='body',
                        created=1,
                    )
                    store.accept(store.sign(event))
                envelopes = []

                def decode(column):
                    if column.startswith(b'{"event":'):
                        envelopes.append(column)
                    return column.decode('utf-8')

                store.db.text_factory = decode
                events, cursor = store.batch(peer, 0, limit=2)
                self.assertEqual([int(e['event']['article'], 16) for e in events], [2, 4])
                self.assertEqual(cursor, 4)
                self.assertEqual(len(envelopes), len(events))
                self.assertEqual(store.batch(peer, cursor)[1], 5)
            finally:
                store.close()

    def test_bounded_export_restart(self):
        class ExportSource:
            title = 'original'
            bodies = 0

            async def select(self, board):
                assert board == 1

            async def snapshot(self, cursor, body=False):
                if cursor > 130:
                    return None
                if body:
                    self.bodies += 1
                return dict(
                    id=cursor,
                    parent=0,
                    created=1,
                    state='LIVE',
                    origin='-',
                    article='-',
                    revision=0,
                    author='alice',
                    title=self.title if cursor == 1 else 'article',
                    body='body\r\n' if body else '',
                )

        with tempfile.TemporaryDirectory() as tmp:
            key = Ed25519PrivateKey.generate()
            node = identity(key.public_key())
            board = 'a' * 64
            origins = {node: {'public': public_bytes(key.public_key()), 'boards': {board}}}
            path = Path(tmp) / 'store'
            core = ExportSource()
            store = Store(path, key, origins, {})
            try:
                self.assertEqual(asyncio.run(export_board(store, core, board, 1)), 128)
                store.close()
                store = Store(path, key, origins, {})
                self.assertEqual(asyncio.run(export_board(store, core, board, 1)), 2)
                self.assertEqual(core.bodies, 130)
                core.title = 'edited after first pass'
                self.assertEqual(asyncio.run(export_board(store, core, board, 1)), 1)
                self.assertEqual(core.bodies, 130)
                self.assertEqual(store.db.execute('SELECT count(*) FROM events').fetchone()[0], 131)
            finally:
                store.close()

    def test_topology(self):
        with tempfile.TemporaryDirectory() as tmp:
            keys = [Ed25519PrivateKey.generate() for _ in range(3)]
            ids = [identity(k.public_key()) for k in keys]
            board = hashlib.sha256(b'shared-board').hexdigest()
            origins = {
                n: {'public': public_bytes(k.public_key()), 'boards': {board}}
                for n, k in zip(ids, keys)
            }

            def open_node(i):
                return Store(
                    Path(tmp) / str(i),
                    keys[i],
                    origins,
                    {n: v for n, v in origins.items() if n != ids[i]},
                )

            stores = [open_node(i) for i in range(len(keys))]
            event = dict(
                version=1,
                origin=ids[0],
                board=board,
                article='1' * 64,
                parent=None,
                revision=1,
                kind='post',
                author='alice',
                title='日本語',
                body='hello\r\n',
                created=1,
            )
            first = stores[0].sign(event)
            self.assertTrue(stores[0].accept(first))
            self.check_ring_and_star_replay(stores)

            for kind, title in [('title', 'renamed'), ('withdraw', '')]:
                event = dict(event, kind=kind, title=title, body='', revision=event['revision'] + 1)
                envelope = stores[0].sign(event)
                stores[0].accept(envelope)
                stores[1].accept(envelope, ids[0])
            stores[1].close()
            stores[1] = open_node(1)
            batch, cursor = stores[1].batch(ids[2], stores[2].cursor(ids[1]))
            for envelope in batch:
                stores[2].accept(envelope, ids[1])
            self.assertEqual(len(stores[2].pending()), 3)

            self.check_rejected_events(stores, ids, first)
            self.check_cursor_and_retry_state(stores, ids)
            self.check_relay_limits(stores, ids, origins, first)
            for s in stores:
                s.close()

    def check_ring_and_star_replay(self, stores):
        for edges in ([(0, 1), (1, 2), (2, 0)], [(0, 1), (0, 2), (1, 0), (2, 0)]):
            for _ in range(4):
                for source, target in edges:
                    a, b = stores[source], stores[target]
                    batch, cursor = a.batch(b.node, b.cursor(a.node))
                    for envelope in batch:
                        b.accept(envelope, a.node)
                    b.acknowledge(a.node, cursor)
        self.assertEqual(
            [s.db.execute('SELECT count(*) FROM events').fetchone()[0] for s in stores],
            [1, 1, 1],
        )

    def check_rejected_events(self, stores, ids, first):
        bad = copy.deepcopy(first)
        bad['event']['title'] = 'forged'
        with self.assertRaises(InvalidSignature):
            stores[2].accept(bad, ids[1])
        conflicting = stores[0].sign(dict(first['event'], title='conflict'))
        with self.assertRaises(ValueError):
            stores[1].accept(conflicting, ids[0])
        private = stores[0].sign(dict(first['event'], board='2' * 64))
        with self.assertRaises(ValueError):
            stores[1].accept(private, ids[0])
        with self.assertRaises(ValueError):
            stores[1].accept(first, '3' * 64)
        for signature in (None, [], True, 'x' * 100):
            with self.assertRaises(ValueError):
                stores[1].accept(dict(first, signature=signature), ids[0])

    def check_cursor_and_retry_state(self, stores, ids):
        with self.assertRaises(ValueError):
            stores[0].batch(ids[1], 10**100)
        with self.assertRaises(ValueError):
            stores[1].acknowledge(ids[0], 10**100)
        stores[1].defer(1, 'temporary failure')
        self.assertNotIn(1, [seq for seq, _ in stores[1].pending()])
        stores[1].applied(1)
        self.assertEqual(stores[1].db.execute('SELECT count(*) FROM retry').fetchone()[0], 0)

    def check_relay_limits(self, stores, ids, origins, first):
        stores[2].origins = {
            n: dict(v, boards=set() if n == ids[0] else v['boards']) for n, v in origins.items()
        }
        self.assertEqual(stores[2].batch(ids[1], 0)[0], [])
        stores[0].maximum = 3
        with self.assertRaises(ValueError):
            stores[0].accept(stores[0].sign(dict(first['event'], article='4' * 64)))


if __name__ == '__main__':
    unittest.main()
