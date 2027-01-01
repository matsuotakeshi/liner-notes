"""Check that uneven, missing or short worker runs cannot count as a pass."""

from types import SimpleNamespace
import unittest
from unittest import mock

import test_zmodem_bbs_soak as slots

import test_zmodem_soak as batches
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


class BatchWorkers(unittest.TestCase):
    def setUp(self):
        self.trace = mock.Mock()
        self.ctx = self.trace.ctx
        self.ctx.Barrier.return_value = self.trace.barrier
        self.ctx.Event.return_value = self.trace.stop
        self.args = SimpleNamespace(parallel=3)
        self.pool = self.trace.pool
        manager = mock.MagicMock()
        manager.__enter__.return_value = self.pool
        manager.__exit__.side_effect = self.join
        for change in (
            mock.patch.object(batches, 'multiprocessing', self.trace.process),
            mock.patch.object(batches, 'ProcessPoolExecutor', return_value=manager),
            mock.patch.object(batches, 'shutil', self.trace.disk),
        ):
            change.start()
            self.addCleanup(change.stop)
        self.trace.process.get_context.return_value = self.ctx
        self.trace.disk.disk_usage.return_value.free = 64 * 1024**2 + 6
        self.tasks = [mock.Mock() for _ in range(self.args.parallel)]
        self.pool.submit.side_effect = self.tasks

    def join(self, *exc):
        self.trace.join()
        return False

    def run_batch(self):
        return batches.run_workers(mock.Mock(), self.args, 1)

    def check_abort(self):
        events = self.trace.mock_calls
        self.assertIn(mock.call.stop.set(), events)
        self.assertIn(mock.call.barrier.abort(), events)
        self.assertLess(events.index(mock.call.stop.set()), events.index(mock.call.join()))
        self.assertLess(events.index(mock.call.barrier.abort()), events.index(mock.call.join()))

    def test_setup_failure_wakes_already_submitted_workers(self):
        self.pool.submit.side_effect = [self.tasks[0], OSError('submit')]
        with self.assertRaisesRegex(OSError, 'submit'):
            self.run_batch()
        self.check_abort()
        self.assertEqual(self.pool.submit.call_count, 2)

    def test_interrupted_collect_notifies_workers_before_pool_join(self):
        self.tasks[0].result.side_effect = KeyboardInterrupt
        with self.assertRaises(KeyboardInterrupt):
            self.run_batch()
        self.check_abort()

    def test_success_keeps_spawn_and_slot_order(self):
        self.assertEqual(self.run_batch(), [t.result.return_value for t in self.tasks])
        self.trace.process.get_context.assert_called_once_with('spawn')
        self.ctx.Barrier.assert_called_once_with(3)
        self.assertEqual([c.args[1] for c in self.pool.submit.call_args_list], [0, 1, 2])
        pool_args = batches.ProcessPoolExecutor.call_args.kwargs
        self.assertIs(pool_args['initializer'], batches.setup)
        self.assertEqual(pool_args['initargs'], (self.trace.barrier, self.trace.stop))
        self.trace.stop.set.assert_not_called()
        self.trace.barrier.abort.assert_not_called()
        self.trace.join.assert_called_once_with()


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
