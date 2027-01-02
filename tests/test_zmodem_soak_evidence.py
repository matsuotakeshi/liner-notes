"""Check that uneven, missing or short worker runs cannot count as a pass."""

import io
from pathlib import Path
import tempfile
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

    def test_two_barriers_and_file_specific_publication_allowance(self):
        slots.prepare_uploads.return_value[0] = (slots.MAXIMUM, 'large')
        self.trace.attach_mock(slots.enter_vault, 'login')
        self.trace.attach_mock(slots.start_receiver, 'receiver')
        self.trace.attach_mock(slots.transfer, 'transfer')
        self.trace.attach_mock(slots.check_publication, 'publication')
        self.client.last_send = 920.0
        self.pool.map.side_effect = lambda upload, indices: [upload(i) for i in indices]
        clock = mock.Mock()
        clock.monotonic.side_effect = [10.0, 1400.0] * slots.SLOTS
        progress = io.StringIO()
        with (
            mock.patch.object(slots, 'sys', SimpleNamespace(stderr=progress)),
            mock.patch.object(slots, 'time', clock),
            mock.patch.object(slots, 'check_vault', self.trace.vault),
        ):
            slots.run('runtime', 'vaultctl', 'lrz', 'lsz')
        self.assertEqual(progress.getvalue(), 'All 24 receivers ready\n')
        stages = [
            entry[0]
            for entry in self.trace.mock_calls
            if entry[0] in ('login', 'barrier.wait', 'receiver', 'transfer', 'publication')
        ]
        self.assertEqual(
            stages,
            ['login', 'barrier.wait', 'receiver', 'barrier.wait', 'transfer', 'publication']
            * slots.SLOTS,
        )
        for i, transfer in enumerate(slots.transfer.call_args_list):
            self.assertEqual(transfer.args[2], ['--', f'probe{i:02}.bin'])
            self.assertEqual(transfer.kwargs['deadline_seconds'], 1500)
            self.assertEqual(transfer.kwargs['publication_seconds'], 1500 if i else 2700)
        self.assertIsNone(self.client.start)
        self.assertEqual(self.client.close.call_count, slots.SLOTS)
        self.assertEqual(self.trace.report.call_args.args[1], 910.0)
        self.assertEqual(self.trace.report.call_args.args[2], [(10.0, 920.0, 1400.0)] * slots.SLOTS)
        events = [entry[0] for entry in self.trace.mock_calls]
        self.assertLess(events.index('shutdown'), events.index('vault'))
        self.assertLess(events.index('vault'), events.index('server.close'))
        self.assertLess(events.index('server.close'), events.index('report'))

    def test_failed_publication_cancels_before_disconnect(self):
        slots.check_publication.side_effect = OSError('publish')
        self.check_failure('publish')
        self.assertIsNone(self.client.start)
        events = self.trace.mock_calls
        self.assertLess(
            events.index(mock.call.barrier.abort()), events.index(mock.call.client.close())
        )

    def test_short_overlap_missing_slot_and_invalid_wire_end_cannot_pass(self):
        complete = [(10, 920, 1400)] * slots.SLOTS
        for case, intervals in (
            ('late start', complete[:-1] + [(21, 1000, 1400)]),
            ('missing slot', complete[:-1]),
            ('publication before send', complete[:-1] + [(10, 920, 919)]),
        ):
            with self.subTest(case=case), mock.patch.object(slots, 'check_vault') as vault:
                self.server.reset_mock()
                self.trace.report.reset_mock()
                self.pool.map.side_effect = None
                self.pool.map.return_value = intervals
                with self.assertRaises(AssertionError):
                    slots.run('runtime', 'vaultctl', 'lrz', 'lsz')
                vault.assert_not_called()
                self.server.close.assert_called_once_with()
                self.trace.report.assert_not_called()

    def test_vault_failure_prevents_reporting_an_exact_duration_pass(self):
        self.pool.map.side_effect = None
        self.pool.map.return_value = [(0, slots.INTERVAL, 1500)] * slots.SLOTS
        with (
            mock.patch.object(slots, 'check_vault', side_effect=OSError('vault')),
            self.assertRaisesRegex(OSError, 'vault'),
        ):
            slots.run('runtime', 'vaultctl', 'lrz', 'lsz')
        self.server.close.assert_called_once_with()
        self.trace.report.assert_not_called()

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


class BatchTiming(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.args = SimpleNamespace(receiver='rz', sender='sz', size=8, files=2, seconds=2, grace=1)
        self.ready = mock.Mock()
        self.stop = mock.Mock()
        self.stop.is_set.return_value = False
        self.engine = mock.Mock()
        self.clock = mock.Mock()
        self.clock.monotonic_ns.return_value = 0
        for change in (
            mock.patch.object(batches, 'ready', self.ready, create=True),
            mock.patch.object(batches, 'failed', self.stop, create=True),
            mock.patch.object(batches, 'ZmodemProcess', return_value=self.engine),
            mock.patch.object(batches, 'peer', side_effect=self.peer),
            mock.patch.object(batches, 'time', self.clock),
        ):
            change.start()
            self.addCleanup(change.stop)
        self.engine.receive_many.side_effect = self.receive

    def exercise(self):
        return batches.worker(2, self.root, self.args)

    def peer(self, sender, names, source, receive):
        self.assertEqual((sender, names), ('sz', ['--', 'data-2-0.bin', 'data-2-1.bin']))
        self.source = source
        return receive(17)

    def receive(self, target, reader, writer, check):
        self.ready.wait.assert_called_once_with(timeout=30)
        self.assertEqual((reader, writer), (17, 17))
        check()
        self.assertFalse(list(target.iterdir()))
        paths = []
        for path in self.source.iterdir():
            dest = target / path.name
            dest.write_bytes(path.read_bytes())
            paths.append(dest)
        return paths

    def test_barrier_delay_excluded_and_clock_not_restarted_for_next_batch(self):
        self.clock.monotonic_ns.side_effect = [
            t * 1_000_000 for t in (0, 10, 5000, 5010, 5100, 5500, 5600, 5650, 5670, 6999, 7000)
        ]
        self.assertEqual(
            self.exercise(),
            dict(
                worker=2,
                batches=2,
                seconds=2.0,
                opened_ns=10_000_000,
                end_ns=7_000_000_000,
                longest_batch_ns=1_400_000_000,
                verified_bytes=32,
            ),
        )
        self.assertEqual(self.engine.receive_many.call_count, 2)
        self.assertFalse(list((self.root / 'received-2').iterdir()))
        self.stop.set.assert_not_called()

    def test_grace_deadline_is_inclusive(self):
        self.clock.monotonic_ns.side_effect = [0, 1, 10, 11, 3_000_000_010, 3_000_000_010]
        self.assertEqual(self.exercise()['seconds'], 3.0)

    def test_one_nanosecond_past_grace_aborts_peers(self):
        self.clock.monotonic_ns.side_effect = [0, 1, 10, 3_000_000_011]
        with self.assertRaisesRegex(TimeoutError, 'allowance'):
            self.exercise()
        self.stop.set.assert_called_once_with()
        self.ready.abort.assert_called_once_with()

    def test_failure_before_start_never_launches_sender(self):
        self.stop.is_set.return_value = True
        with self.assertRaisesRegex(RuntimeError, 'another transfer'):
            self.exercise()
        batches.peer.assert_not_called()
        self.ready.wait.assert_not_called()

    def test_barrier_failure_never_starts_receiver(self):
        self.ready.wait.side_effect = TimeoutError('barrier')
        with self.assertRaisesRegex(TimeoutError, 'barrier'):
            self.exercise()
        self.engine.receive_many.assert_not_called()
        self.stop.set.assert_called_once_with()

    def test_corrupt_batch_is_not_deleted_or_counted(self):
        def corrupt(*args):
            paths = self.receive(*args)
            path = paths[-1]
            path.write_bytes(bytes(255 - b for b in path.read_bytes()))
            return paths

        self.engine.receive_many.side_effect = corrupt
        with self.assertRaisesRegex(ValueError, 'payload mismatch'):
            self.exercise()
        self.assertEqual(len(list((self.root / 'received-2').iterdir())), 2)
        self.stop.set.assert_called_once_with()
        self.ready.abort.assert_called_once_with()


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
