"""Check that uneven, missing or short worker runs cannot count as a pass."""

from types import SimpleNamespace
import unittest
from unittest import mock

import test_zmodem_bbs_soak as slots

from test_zmodem_soak import summarize


class SlotFailure(unittest.TestCase):
    def setUp(self):
        self.trace = mock.Mock()
        self.pool = mock.Mock()
        self.pool.map.side_effect = self.run_worker
        self.barrier = self.trace.barrier
        self.failed = self.trace.failed
        self.server = self.trace.server
        self.client = self.trace.client
        pool = mock.MagicMock()
        pool.__enter__.return_value = self.pool
        pool.__exit__.side_effect = lambda *args: self.trace.shutdown()
        self.trace.shutdown.return_value = False
        for change in (
            mock.patch.object(slots, 'subprocess'),
            mock.patch.object(slots, 'write_transfer_helper'),
            mock.patch.object(
                slots, 'prepare_uploads', return_value=[(1024, 'digest')] * slots.SLOTS
            ),
            mock.patch.object(slots, 'Server', return_value=self.server),
            mock.patch.object(slots, 'threading', self.trace.sync),
            mock.patch.object(slots, 'ThreadPoolExecutor', return_value=pool),
            mock.patch.object(slots, 'Paced', self.trace.connect),
            mock.patch.object(slots, 'enter_vault'),
            mock.patch.object(slots, 'start_receiver'),
            mock.patch.object(slots, 'transfer', return_value=(0, b'published', None)),
            mock.patch.object(slots, 'check_publication'),
            mock.patch.object(slots, 'report_slots', self.trace.report),
        ):
            change.start()
            self.addCleanup(change.stop)
        self.trace.connect.return_value = self.client
        self.trace.sync.Barrier.return_value = self.barrier
        self.trace.sync.Event.return_value = self.failed

    def run_worker(self, upload, indices):
        try:
            return [upload(1)]
        except OSError:
            # map may be waiting for an earlier slot. The failing worker must
            # wake its peers without waiting for the caller to see the error.
            self.assertTrue(self.failed.set.called)
            self.assertTrue(self.barrier.abort.called)
            raise

    def check_failure(self, message):
        with self.assertRaisesRegex(OSError, message):
            slots.run('runtime', 'vaultctl', 'lrz', 'lsz')
        self.trace.report.assert_not_called()
        self.server.close.assert_called_once_with()
        events = self.trace.mock_calls
        self.assertIn(mock.call.failed.set(), events)
        self.assertIn(mock.call.barrier.abort(), events)
        self.assertLess(
            events.index(mock.call.failed.set()), events.index(mock.call.barrier.abort())
        )
        self.assertLess(events.index(mock.call.barrier.abort()), events.index(mock.call.shutdown()))

    def test_connect_failure_wakes_other_slots_before_pool_shutdown(self):
        self.trace.connect.side_effect = OSError('connect')
        self.check_failure('connect')
        self.client.close.assert_not_called()

    def test_receiver_failure_aborts_before_disconnect(self):
        slots.start_receiver.side_effect = OSError('receiver')
        self.check_failure('receiver')
        self.client.close.assert_called_once_with()
        events = self.trace.mock_calls
        self.assertLess(
            events.index(mock.call.barrier.abort()), events.index(mock.call.client.close())
        )

    def test_client_close_failure_wakes_other_slots(self):
        self.client.close.side_effect = OSError('disconnect')
        self.check_failure('disconnect')
        self.client.close.assert_called_once_with()

    def test_submission_failure_breaks_barrier_before_joining_pool(self):
        self.pool.map.side_effect = OSError('worker')
        self.check_failure('worker')
        self.trace.connect.assert_not_called()

    def test_barrier_setup_cannot_leave_the_server_running(self):
        self.trace.sync.Barrier.side_effect = OSError('barrier')
        with self.assertRaisesRegex(OSError, 'barrier'):
            slots.run('runtime', 'vaultctl', 'lrz', 'lsz')
        if slots.Server.called:
            self.server.close.assert_called_once_with()
        self.trace.report.assert_not_called()


class SoakEvidence(unittest.TestCase):
    def setUp(self):
        self.args = SimpleNamespace(seconds=2, parallel=2, min_batches=2, files=16, size=1024)
        self.rows = [
            dict(
                worker=i,
                opened_ns=i,
                end_ns=2_000_000_001 + i,
                batches=i + 2,
                verified_bytes=(i + 2) * 16384,
            )
            for i in range(2)
        ]

    def test_shared_interval_and_totals(self):
        self.assertEqual(
            summarize(self.rows, self.args),
            dict(overlap_ns=2_000_000_000, batches=5, verified_files=80, verified_bytes=81920),
        )

    def test_individual_durations_do_not_prove_overlap(self):
        self.rows[1].update(opened_ns=2)
        with self.assertRaisesRegex(ValueError, "interval"):
            summarize(self.rows, self.args)

    def test_missing_or_duplicate_slot(self):
        for rows in (self.rows[:1], [self.rows[0]] * 2):
            with self.assertRaisesRegex(ValueError, "worker"):
                summarize(rows, self.args)

    def test_each_worker_must_repeat_and_account_for_every_byte(self):
        for patch in (dict(batches=1, verified_bytes=16384), dict(verified_bytes=32767)):
            with self.assertRaisesRegex(ValueError, "counts"):
                summarize([dict(self.rows[0], **patch), self.rows[1]], self.args)


if __name__ == "__main__":
    unittest.main()
