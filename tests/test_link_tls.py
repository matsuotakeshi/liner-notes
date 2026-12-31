"""Real mutual TLS: pinned keys, pull/replay, unregistered and wrong server."""

import asyncio
from contextlib import contextmanager
import hashlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import link_transport as tls
from connection_fixture import close_in_order
from link_fixture import other_stations
from link_store import Store
from cryptography.hazmat.primitives.serialization import load_pem_private_key


@contextmanager
def open_peer_stores(root, ids, board, prefix):
    origins = {
        node: {
            'public': tls.certificate_node(root / str(i) / 'identity.crt')[1],
            'boards': {board},
        }
        for i, node in enumerate(ids)
    }
    stores = []
    try:
        for i, node in enumerate(ids):
            key = load_pem_private_key((root / str(i) / 'identity.key').read_bytes(), None)
            peers = other_stations(origins, node)
            stores.append(Store(root / f'{prefix}{i}', key, origins, peers))
        yield stores
    finally:
        close_in_order(stores)


@contextmanager
def peer_stations(count, board, prefix):
    """Close the stores before deleting the temporary station identities."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        ids = [tls.generate(root / str(i), 'BBS ' + str(i)) for i in range(count)]
        with open_peer_stores(root, ids, board, prefix) as stores:
            yield root, ids, stores


@contextmanager
def unregistered_peer(store, node):
    """Keep the certificate trusted while dropping the direct peer for one pull."""
    saved = store.peers.pop(node)
    try:
        yield
    finally:
        store.peers[node] = saved


def seed_post(store, node, board, *, title, body):
    event = dict(
        version=1,
        origin=node,
        board=board,
        article='1' * 64,
        parent=None,
        revision=1,
        kind='post',
        author='alice',
        title=title,
        body=body,
        created=1,
    )
    store.accept(store.sign(event))


def frame_reader(raw):
    reader = asyncio.StreamReader()
    reader.feed_data(struct.pack('!I', len(raw)) + raw)
    reader.feed_eof()
    return reader


class Transport(unittest.IsolatedAsyncioTestCase):
    async def test_rotation_keeps_pinned_identity(self):
        board = 'a' * 64
        with peer_stations(2, board, 'db') as (p, ids, stores):
            first, changed = tls.rotate_tls(p / '0')
            self.assertTrue(changed)
            same, changed = tls.rotate_tls(p / '0')
            self.assertFalse(changed)
            self.assertEqual(first, same)
            new, changed = tls.rotate_tls(p / '0', True)
            self.assertTrue(changed)
            self.assertNotEqual(first, new)
            self.assertNotEqual((first / 'key.pem').read_bytes(), (new / 'key.pem').read_bytes())
            self.assertEqual(tls.certificate_node(p / '0/identity.crt')[0], ids[0])
            seed_post(stores[0], ids[0], board, title='rotation', body='same origin')
            server = await asyncio.start_server(
                lambda r, w: tls.serve(stores[0], r, w),
                '127.0.0.1',
                0,
                ssl=tls.rotated_context(p / '0', [p / '1/identity.crt'], True),
            )
            async with server:
                self.assertEqual(
                    await tls.pull(
                        stores[1],
                        ids[0],
                        '127.0.0.1',
                        server.sockets[0].getsockname()[1],
                        tls.rotated_context(p / '1', [p / '0/identity.crt']),
                    ),
                    1,
                )

    async def test_json_node_budget_includes_pending_siblings(self):
        async def array(width):
            raw = b'[[' + b','.join([b'0'] * width) + b'],0]'
            reader = frame_reader(raw)
            return await tls.receive(reader)

        width = tls.JSON_NODES_MAX - 3
        self.assertEqual(len((await array(width))[0]), width)
        with self.assertRaises(ValueError):
            await array(width + 1)

    async def test_malformed_frames(self):
        for raw in (b'{"version":1,"version":1}', b'[' * 2000 + b']' * 2000, b'NaN'):
            reader = frame_reader(raw)
            with self.assertRaises(ValueError):
                await tls.receive(reader)
        reader = asyncio.StreamReader()
        reader.feed_data(struct.pack('!I', tls.FRAME_MAX + 1))
        with self.assertRaises(ValueError):
            await tls.receive(reader)

    async def test_exchange(self):
        board = hashlib.sha256(b'shared').hexdigest()
        with peer_stations(3, board, 'store') as (p, ids, stores):
            seed_post(stores[0], ids[0], board, title='hello', body='body\r\n')
            errors = []

            async def handler(reader, writer):
                try:
                    await tls.serve(stores[0], reader, writer)
                except (ValueError, ConnectionError, asyncio.IncompleteReadError) as e:
                    errors.append(type(e).__name__)

            server = await asyncio.start_server(
                handler,
                '127.0.0.1',
                0,
                ssl=tls.context(p / '0', [p / '1/identity.crt', p / '2/identity.crt'], True),
            )
            async with server:
                port = server.sockets[0].getsockname()[1]
                ctx = tls.context(p / '1', [p / '0/identity.crt'])
                self.assertEqual(await tls.pull(stores[1], ids[0], '127.0.0.1', port, ctx), 1)
                self.assertEqual(await tls.pull(stores[1], ids[0], '127.0.0.1', port, ctx), 0)
                with self.assertRaises(ValueError):
                    await tls.pull(stores[1], ids[2], '127.0.0.1', port, ctx)
                # A certificate can be TLS-valid but not an allowed direct peer.
                with unregistered_peer(stores[0], ids[2]):
                    with self.assertRaises((ConnectionError, asyncio.IncompleteReadError)):
                        await tls.pull(
                            stores[2],
                            ids[0],
                            '127.0.0.1',
                            port,
                            tls.context(p / '2', [p / '0/identity.crt']),
                        )
                self.assertEqual(len(stores[1].pending()), 1)


if __name__ == '__main__':
    unittest.main()
