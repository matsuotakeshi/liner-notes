"""Compacted signed history: offline peer catch-up, bootstrap, replay, physical purge."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from link_store import Store
from link_fixture import board_origins, other_stations, station_keys
from link_maintenance import snapshot, bootstrap, report


class Checkpoints(unittest.TestCase):
    @staticmethod
    def _post_withdraw_and_reply(publisher, board, ids, secret):
        event = dict(
            version=1,
            origin=ids[0],
            board=board,
            article='1' * 64,
            parent=None,
            revision=1,
            kind='post',
            author='alice',
            title='old',
            body=secret,
            created=1,
        )
        first = publisher.sign(event)
        publisher.accept(first)
        publisher.accept(
            publisher.sign(dict(event, kind='withdraw', revision=2, title='', body=''))
        )
        reply = dict(
            event,
            article='2' * 64,
            parent=dict(origin=ids[0], article='1' * 64),
            title='reply',
            body='remaining',
        )
        publisher.accept(publisher.sign(reply))
        return first

    def _check_offline_peer(self, publisher, peer, ids, first):
        envelopes, cursor = publisher.batch(ids[1], 0)
        self.assertEqual(len(envelopes), 2)
        for e in envelopes:
            peer.accept(e, ids[0])
        peer.acknowledge(ids[0], cursor)
        self.assertFalse(peer.accept(first, ids[0]), 'old post cannot resurrect withdrawn body')
        self.assertEqual(peer.compact(), 0, 'unapplied checkpoint must not remove predecessors')

    def _check_rejected_snapshots(self, root, restore):
        with self.assertRaises(ValueError):
            restore('snapshot', 'c')
        damaged = (root / 'snapshot').read_text().replace('remaining', 'tampered')
        (root / 'bad').write_text(damaged)
        with self.assertRaises(Exception):
            restore('bad', 'failed')
        self.assertFalse((root / 'failed').exists())
        (root / 'truncated').write_bytes(
            b'\n'.join((root / 'snapshot').read_bytes().split(b'\n')[:-2]) + b'\n'
        )
        with self.assertRaises(ValueError):
            restore('truncated', 'incomplete')
        self.assertFalse(
            (root / 'incomplete').exists(),
            'newline-aligned truncation must not publish a partial snapshot',
        )

    def test_compaction_bootstrap(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            keys, ids = station_keys(3)
            board = 'a' * 64
            origins = board_origins(keys, ids, board)

            a = Store(root / 'a', keys[0], origins, other_stations(origins, ids[0]))
            b = Store(root / 'b', keys[1], origins, other_stations(origins, ids[1]))
            secret = 'REMOVED-BODY-74-MUST-NOT-SURVIVE'
            first = self._post_withdraw_and_reply(a, board, ids, secret)
            self.assertEqual(a.make_checkpoints(), 2)
            self.assertEqual(a.make_checkpoints(), 0)
            self.assertEqual(a.compact(), 3)
            self.assertNotIn(secret.encode(), (root / 'a').read_bytes())
            self._check_offline_peer(a, b, ids, first)

            def restore(source, destination):
                return bootstrap(
                    root / source,
                    root / destination,
                    keys[2],
                    origins,
                    other_stations(origins, ids[2]),
                )

            self.assertEqual(snapshot(a, root / 'snapshot'), 2)
            self.assertEqual(restore('snapshot', 'c'), 2)
            c = Store(root / 'c', keys[2], origins, other_stations(origins, ids[2]))
            self.assertEqual(len(c.pending()), 2)
            self.assertNotIn(secret, (root / 'snapshot').read_text())
            self.assertEqual(report(c)['pending'], 2)
            self._check_rejected_snapshots(root, restore)
            for store in (a, b, c):
                store.close()


if __name__ == '__main__':
    unittest.main()
