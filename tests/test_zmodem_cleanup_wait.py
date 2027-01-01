"""Interrupted transfer cleanup and receiver retention options."""

import contextlib
import errno
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch
import test_zmodem_batch_resume as target
import test_zmodem_workflows as workflows
import zmodem_connector as connector


def interrupted_receiver(root):
    """Exit the fixture child after the journal and a partial have been written."""
    import vault_zmodem
    from test_zmodem_recovery import Ledger

    def interrupt(argv, *, cwd, **kwargs):
        journal = pathlib.Path(argv[argv.index("--journal") + 1])
        journal.write_bytes(b"unfinished receipt")
        (cwd / "part.bin").write_bytes(b"part")
        os._exit(73)  # Simulate loss of the helper without any Python cleanup.

    class Receiver(connector.ZmodemProcess):
        def receive_many(self, *args):
            with (
                patch.object(self, "executable", return_value="/fixture/lrz"),
                patch.object(connector.subprocess, "Popen", side_effect=interrupt),
            ):
                return super().receive_many(*args)

    os.umask(0o077)
    engine = Receiver(scratch_directory=root, keep_incomplete=True)
    vault_zmodem.runtime_receive(Ledger(), engine, "host", 2222, "alice", root, batch=True)


@unittest.skipUnless(os.name == "posix", "requires POSIX spool leases")
class InterruptedJournal(unittest.TestCase):
    def run_interrupted_receiver(self, root):
        child = subprocess.run(
            [
                sys.executable,
                "-B",
                "-c",
                "from test_zmodem_cleanup_wait import interrupted_receiver;"
                "import sys; interrupted_receiver(sys.argv[1])",
                str(root),
            ],
            stdin=subprocess.DEVNULL,
            cwd=pathlib.Path(__file__).resolve().parent,
            timeout=30,
        )
        self.assertEqual(child.returncode, 73)

    def check_resumed_payload(self, result, ledger):
        self.assertEqual(result[:2], (1, len(b"part restored")))
        self.assertEqual(ledger.records[1][2], "part.bin")
        self.assertEqual(ledger.records[1][4], b"part restored")

    def test_resume_reclaims_only_the_interrupted_receivers_journal(self):
        import vault_zmodem
        from test_zmodem_recovery import Ledger

        class Resume:
            def receive_many_resume(self, data, input_fd, output_fd, authorize):
                authorize()
                (partial,) = data.iterdir()
                if partial.read_bytes() != b"part":
                    raise AssertionError("Missing partial payload")
                partial.write_bytes(b"part restored")
                return [partial]

        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder).resolve()
            # An unrelated transfer's scratch area must never be swept.
            unrelated = root / "liner-zmodem-log-other"
            unrelated.mkdir(mode=0o700)
            marker = unrelated / "engine.log"
            marker.write_bytes(b"other")
            self.run_interrupted_receiver(root)
            (work,) = root.glob("pending-*")
            self.assertEqual(len(list(root.glob("**/engine.log"))), 2)
            # On Solaris the lock holder may observe EOF after the receiver exits.
            # Wait for the lease to clear. Resume must succeed on the first call.
            target.wait_for_partials(root, ["part.bin"])
            ledger = Ledger()
            result = vault_zmodem.runtime_receive(
                ledger, Resume(), "host", 2222, "alice", root, batch=True, resume=True
            )
            self.check_resumed_payload(result, ledger)
            self.assertFalse(work.exists())
            self.assertEqual(marker.read_bytes(), b"other")
            self.assertEqual(target.spool_contents(root), [unrelated])


class SpoolCleanup(unittest.TestCase):
    def test_reports_only_counts_from_the_failing_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            workflows.assert_spool_empty(root)
            entries = [
                root / name
                for name in ('pfile-private', 'pfile-second', 'liner-zmodem-log-private', 'private')
            ]
            with patch.object(workflows, 'spool_contents', side_effect=[entries, []]) as scan:
                with self.assertRaises(AssertionError) as error:
                    workflows.assert_spool_empty(root)
            scan.assert_called_once_with(root)
            self.assertEqual(str(error.exception), 'spool not empty: pfile=2 log=1 other=1')


class IncompleteReceiveOption(unittest.TestCase):
    def test_only_resumable_zmodem_receives_request_engine_retention(self):
        scenarios = (
            ('z', True, True, True),
            ('z', True, False, False),
            ('z', False, True, False),
            ('x', True, True, False),
            ('y', True, True, False),
        )
        with tempfile.TemporaryDirectory() as stage:
            for protocol, receive, keep, expected in scenarios:
                with self.subTest(protocol=protocol, receive=receive, keep=keep):
                    self.check_option(stage, protocol, receive, keep, expected)

    def check_option(self, stage, protocol, receive, keep, expected):
        posix = SimpleNamespace(name='posix', defpath=os.defpath)
        with (
            patch.object(connector, 'os', posix),
            patch.object(connector.ZmodemProcess, 'executable', return_value='/local/engine'),
            patch.object(connector, 'raw_terminal', return_value=contextlib.nullcontext()),
            patch.object(connector.subprocess, 'Popen', side_effect=OSError('fixture')) as start,
        ):
            engine = connector.ZmodemProcess(protocol=protocol, keep_incomplete=keep)
            with self.assertRaisesRegex(OSError, 'fixture'):
                engine._run('engine', [], stage, 0, 1, lambda: None, receive)
        self.assertEqual('--keep-incomplete' in start.call_args.args[0], expected)


class Clock:
    def __init__(self, callback=lambda: None):
        self.now = 0
        self.callback = callback

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds
        self.callback()


class InheritedReceiverTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)
        self.marker = self.root / 'stop'
        self.owner = Mock()
        self.owner.wait.return_value = 0
        self.owner.poll.return_value = 0
        self.active = {'id': 'pending', 'phase': 'active'}
        self.released = {'id': 'pending', 'phase': 'interrupted'}
        self.snapshots = []
        self.removals = []
        self.delay = 1

    def manage(self, root, action, name=None, apply=False):
        self.assertEqual(root, self.root)
        if action == 'list':
            stopping = self.marker.exists()
            self.snapshots.append(stopping)
            if not stopping:
                return [self.active]
            if self.delay > 0:
                self.delay -= 1
                return [self.active]
            return [self.released]
        self.assertEqual(action, 'remove')
        self.removals.append((name, apply))
        return {'applied': apply}

    def check(self, notice='1234\n'):
        with (
            patch.object(workflows.subprocess, 'Popen', return_value=self.owner),
            patch.object(workflows, 'read_peer_line', side_effect=[notice]),
            patch.object(workflows, 'manage', side_effect=self.manage),
            patch.object(workflows, 'time', Clock()),
        ):
            workflows.check_inherited_receiver(self.root)

    def test_only_remove_same_transfer_after_release_and_preview(self):
        self.check()
        self.assertEqual(self.snapshots, [False, True, True])
        self.assertEqual(self.removals, [('pending', False), ('pending', True)])
        self.owner.wait.assert_called_once_with(timeout=5)
        self.owner.kill.assert_not_called()
        self.assertFalse(self.marker.exists())

    def test_failed_announcement_still_signals_receiver_and_reaps_owner(self):
        self.owner.poll.return_value = None
        self.owner.stdout.close.side_effect = lambda: self.assertTrue(self.owner.wait.called)
        with self.assertRaises(TimeoutError):
            self.check(TimeoutError('startup'))
        self.owner.kill.assert_called_once_with()
        self.owner.wait.assert_called_once_with(timeout=5)
        self.assertEqual(self.snapshots, [True, True])
        self.assertEqual(self.removals, [])
        self.assertFalse(self.marker.exists())

    def test_owner_exit_failure_never_removes_data(self):
        self.owner.wait.return_value = 7
        with self.assertRaises(AssertionError):
            self.check()
        self.assertEqual(self.snapshots, [True, True])
        self.assertFalse(self.removals)

    def test_changed_identity_cannot_authorize_removal(self):
        self.released['id'] = 'other'
        with self.assertRaises(AssertionError):
            self.check()
        self.assertFalse(self.removals)

    def test_active_receiver_has_a_deadline_and_is_not_removed(self):
        self.delay = 1000
        with self.assertRaises(AssertionError):
            self.check()
        self.assertLessEqual(len(self.snapshots), 252)
        self.assertFalse(self.removals)


class TransferTerminalTests(unittest.TestCase):
    def test_terminal_closes_once_on_either_side_of_the_cut(self):
        for cut in (False, True):
            with self.subTest(cut=cut), socket.socket() as sock:
                terminal = SimpleNamespace(sock=sock, close=Mock(side_effect=sock.close))
                with patch.object(target, 'Telnet', return_value=terminal):
                    with self.assertRaisesRegex(RuntimeError, 'interrupted'):
                        with target.transfer_terminal(1234) as active:
                            if cut:
                                active.close()
                            raise RuntimeError('interrupted')
                self.assertEqual(sock.fileno(), -1)
                terminal.close.assert_called_once_with()

    def test_connector_setup_failure_releases_terminal_before_server(self):
        events = []
        server = SimpleNamespace(port=1234, close=lambda: events.append('server'))
        with (
            socket.socket() as sock,
            patch.object(target.subprocess, 'run'),
            patch.object(target, 'write_transfer_helper'),
            patch.object(target, 'register_alice'),
            patch.object(target, 'Server', return_value=server),
            patch.object(target, 'Telnet') as telnet,
            patch.object(target, 'LineConnector', side_effect=OSError('connector setup')),
        ):
            telnet.return_value.sock = sock
            telnet.return_value.close.side_effect = lambda: events.append('terminal')
            with self.assertRaisesRegex(OSError, 'connector setup'):
                target.run('bbs', 'ctl', 'receiver', 'sender')
        self.assertEqual(events, ['terminal', 'server'])


class CleanupWait(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.data = self.root / 'pending-test' / 'data'
        self.data.mkdir(parents=True)
        (self.data / 'one.bin').write_bytes(b'one')

    def test_mixed_work_areas_are_not_locked_as_one_batch(self):
        other = self.root / 'pending-other' / 'data'
        other.mkdir(parents=True)
        (other / 'two.bin').write_bytes(b'two')
        clock = Clock()
        with (
            patch.object(target, 'time', clock),
            patch.object(target, 'file_lock') as lock,
            self.assertRaisesRegex(AssertionError, 'file set mismatch'),
        ):
            target.wait_for_partials(self.root, ['one.bin', 'two.bin'], timeout=0.04)
        lock.assert_not_called()
        self.assertEqual(clock.now, 0.04)

    def test_changed_while_acquiring_lock_is_checked_again_before_return(self):
        extra = self.data / 'extra'
        events = []

        @contextlib.contextmanager
        def lease(path, *, create):
            self.assertEqual((path, create), (self.data.parent / 'lock', False))
            events.append('lock')
            if len(events) == 1:
                extra.touch()
            try:
                yield
            finally:
                events.append('unlock')

        def retry():
            events.append('sleep')
            extra.unlink()

        with patch.object(target, 'time', Clock(retry)), patch.object(target, 'file_lock', lease):
            files = target.wait_for_partials(self.root, ['one.bin'])
        self.assertEqual(files, [self.data / 'one.bin'])
        self.assertEqual(events, ['lock', 'unlock', 'sleep', 'lock', 'unlock'])

    def test_missing_file_during_stat_starts_a_fresh_snapshot(self):
        original = pathlib.Path.stat
        path = self.data / 'one.bin'
        clock = Clock()

        def stat(entry, *args, **kwargs):
            if entry == path and clock.now == 0:
                raise FileNotFoundError(errno.ENOENT, 'removed')
            return original(entry, *args, **kwargs)

        with (
            patch.object(target, 'time', clock),
            patch.object(pathlib.Path, 'stat', stat),
            patch.object(target, 'file_lock', return_value=contextlib.nullcontext()) as lock,
        ):
            self.assertEqual(target.wait_for_partials(self.root, ['one.bin']), [path])
        lock.assert_called_once_with(self.data.parent / 'lock', create=False)
        self.assertEqual(clock.now, 0.1)

    def test_disconnect_waits_for_last_payload_to_exceed_threshold(self):
        path = self.data / 'two.bin'
        path.write_bytes(b'x' * 1024)
        (self.data.parent / 'liner-zmodem-log-test').mkdir()
        clock = Clock(lambda: path.write_bytes(b'x' * 1025))
        with patch.object(target, 'time', clock):
            target._wait_for_staged_receiver(self.root, ['one.bin', 'two.bin'], 1)
        self.assertEqual(clock.now, 0.05)

    def test_ready_partial_requires_one_journal_in_same_work_area(self):
        (self.data / 'one.bin').write_bytes(b'x' * 1025)
        for count in range(3):
            with self.subTest(count=count):
                if count:
                    (self.data.parent / f'liner-zmodem-log-{count}').mkdir()
                with patch.object(target, 'time', Clock()):
                    if count == 1:
                        target._wait_for_staged_receiver(self.root, 'one.bin', 1)
                    else:
                        with self.assertRaisesRegex(AssertionError, 'receiver journal'):
                            target._wait_for_staged_receiver(self.root, 'one.bin', 1)

    def test_ready_returns_immediately(self):
        clock = Clock()
        with (
            patch.object(target, 'time', clock),
            patch.object(target, 'file_lock', return_value=contextlib.nullcontext()) as lock,
        ):
            self.assertEqual(
                target.wait_for_partials(self.root, ['one.bin']), [self.data / 'one.bin']
            )
        self.assertEqual(clock.now, 0)
        lock.assert_called_once_with(self.data.parent / 'lock', create=False)

    def test_waits_for_delayed_file(self):
        clock = Clock(
            lambda: (self.data / 'two.bin').write_bytes(b'two') if clock.now >= 2 else None
        )
        with (
            patch.object(target, 'time', clock),
            patch.object(target, 'file_lock', side_effect=lambda *a, **k: contextlib.nullcontext()),
        ):
            self.assertEqual(len(target.wait_for_partials(self.root, ['one.bin', 'two.bin'])), 2)
        self.assertGreaterEqual(clock.now, 2)

    def test_waits_for_receiver_lock(self):
        clock = Clock()

        def lease(*a, **k):
            if clock.now < 3:
                raise BlockingIOError(errno.EAGAIN, 'busy')
            return contextlib.nullcontext()

        with (
            patch.object(target, 'time', clock),
            patch.object(target, 'file_lock', side_effect=lease),
        ):
            target.wait_for_partials(self.root, ['one.bin'])
        self.assertGreaterEqual(clock.now, 3)

    def test_missing_or_extra_files_time_out_with_diagnostics(self):
        for expected in (['one.bin', 'two.bin'], ['two.bin']):
            clock = Clock()
            with patch.object(target, 'time', clock), patch.object(target, 'file_lock') as lock:
                with self.assertRaisesRegex(
                    AssertionError, 'observed=.*one.bin.*3.*file set mismatch'
                ):
                    target.wait_for_partials(self.root, expected, timeout=1)
            self.assertEqual(clock.now, 1)
            lock.assert_not_called()

    def test_busy_lock_times_out(self):
        clock = Clock()
        with (
            patch.object(target, 'time', clock),
            patch.object(target, 'file_lock', side_effect=BlockingIOError(errno.EAGAIN, 'busy')),
        ):
            with self.assertRaisesRegex(AssertionError, 'lock/file unavailable'):
                target.wait_for_partials(self.root, ['one.bin'], timeout=1)
        self.assertEqual(clock.now, 1)

    def test_unexpected_io_error_is_not_retried(self):
        clock = Clock()
        with (
            patch.object(target, 'time', clock),
            patch.object(target, 'file_lock', side_effect=OSError(errno.EIO, 'disk')),
        ):
            with self.assertRaises(OSError):
                target.wait_for_partials(self.root, ['one.bin'])
        self.assertEqual(clock.now, 0)


if __name__ == '__main__':
    unittest.main()
