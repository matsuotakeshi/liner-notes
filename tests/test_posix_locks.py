"""Native flock and Solaris-compatible process leases, without private hosts."""

from contextlib import ExitStack, closing, contextmanager
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import Mock, patch

from connection_fixture import read_peer_line
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
import posix_locks as locks


def child_mode():
    mode, path, backend = sys.argv[2:5]
    locks.RECORD_LOCKS = backend == 'record'
    if mode == 'game':
        print('READY', flush=True)
        sys.stdin.buffer.read(1)
        os.close(int(path))
        return
    lease = locks.file_lock(path)
    try:
        game = subprocess.Popen(
            [sys.executable, __file__, '--child', 'game', str(lease.inheritable_fd), backend],
            pass_fds=(lease.inheritable_fd,),
            start_new_session=True,
        )
        game.wait()
    finally:
        lease.close()


def reap_if_running(child, *, group=False):
    if child.poll() is not None:
        return
    if group:
        os.killpg(child.pid, signal.SIGKILL)
    else:
        child.kill()
    child.wait(timeout=5)


def finish_client(child, *, owner):
    with closing(child.stderr), closing(child.stdout):
        if owner:
            # Release the game through EOF even when the owner has already died.
            try:
                child.stdin.close()
            finally:
                reap_if_running(child, group=True)
        else:
            with closing(child.stdin):
                reap_if_running(child)


@contextmanager
def ready_client(child, *, owner):
    """Wait for the complete announcement even if only a prefix was readable."""
    try:
        line = read_peer_line(child.stdout, timeout=5)
        if line != b'READY\n':
            raise AssertionError(('expected READY', line))
        yield
    finally:
        finish_client(child, owner=owner)


@contextmanager
def waiting_holder(path):
    """Close inherited ends and signal EOF before waiting for a lock reply."""
    with ExitStack() as pending:
        with ExitStack() as eof, ExitStack() as inherited:
            fd = os.open(path, os.O_RDWR)
            inherited.callback(os.close, fd)
            watch, lease = os.pipe()
            inherited.callback(os.close, watch)
            eof.callback(os.close, lease)
            answer, ack = os.pipe()
            pending.callback(os.close, answer)
            inherited.callback(os.close, ack)
            child = subprocess.Popen(
                [
                    sys.executable,
                    '-I',
                    '-B',
                    str(ROOT / 'scripts/posix_locks.py'),
                    '--hold',
                    str(fd),
                    str(watch),
                    str(ack),
                    '0',
                ],
                pass_fds=(fd, watch, ack),
                start_new_session=True,
            )
            pending.callback(reap_if_running, child)
        yield child, answer


class WaitingHolderCleanupTests(unittest.TestCase):
    def setUp(self):
        self.ends = Mock()
        self.ends.open.return_value = 10
        self.ends.pipe.side_effect = [(11, 12), (13, 14)]
        self.child = Mock()
        self.child.poll.return_value = None
        self.path = Path("test-lock")
        for hook in (
            patch(__name__ + '.os', self.ends),
            patch.object(subprocess, 'Popen', return_value=self.child),
        ):
            self.addCleanup(hook.stop)
            hook.start()

    def closed(self):
        return [item.args[0] for item in self.ends.close.call_args_list]

    def test_only_read_end_survives_startup(self):
        with waiting_holder(self.path) as (child, answer):
            self.assertIs(child, self.child)
            self.assertEqual(answer, 13)
            self.assertCountEqual(self.closed(), [10, 11, 12, 14])
            subprocess.Popen.assert_called_once_with(
                [
                    sys.executable,
                    '-I',
                    '-B',
                    str(ROOT / 'scripts/posix_locks.py'),
                    '--hold',
                    '10',
                    '11',
                    '14',
                    '0',
                ],
                pass_fds=(10, 11, 14),
                start_new_session=True,
            )
            child.poll.return_value = 0
        self.assertCountEqual(self.closed(), range(10, 15))
        child.kill.assert_not_called()

    def test_pipe_failure_releases_completed_pairs_and_file(self):
        for opened in ([], [(11, 12)]):
            with self.subTest(opened=opened):
                self.ends.close.reset_mock()
                self.ends.pipe.side_effect = [*opened, OSError('pipe')]
                with self.assertRaisesRegex(OSError, 'pipe'), waiting_holder(self.path):
                    self.fail('unexpected child')
                self.assertCountEqual(self.closed(), range(10, 11 + 2 * len(opened)))
                subprocess.Popen.assert_not_called()

    def test_failed_spawn_closes_every_descriptor(self):
        subprocess.Popen.side_effect = OSError('launch')
        with self.assertRaisesRegex(OSError, 'launch'), waiting_holder(self.path):
            self.fail('unexpected child')
        self.assertCountEqual(self.closed(), range(10, 15))

    def test_close_failure_still_reaps_child_and_closes_other_ends(self):
        def release(fd):
            if fd == 14:
                raise OSError('release')

        self.ends.close.side_effect = release
        with self.assertRaisesRegex(OSError, 'release'), waiting_holder(self.path):
            self.fail('unexpected wait')
        self.assertCountEqual(self.closed(), range(10, 15))
        self.child.kill.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)

    def test_interrupted_wait_reaps_and_closes_read_end(self):
        with self.assertRaisesRegex(RuntimeError, 'wait'), waiting_holder(self.path):
            raise RuntimeError('wait')
        self.assertCountEqual(self.closed(), range(10, 15))
        self.child.kill.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)

    def test_ready_client_keeps_the_pipes_until_the_operation_finishes(self):
        self.child.stdout.readline.return_value = b'READY\n'
        with ready_client(self.child, owner=False):
            self.child.stdin.close.assert_not_called()
            self.child.stdout.close.assert_not_called()
            self.child.poll.return_value = 0
        self.child.kill.assert_not_called()
        self.child.stdout.close.assert_called_once_with()
        self.child.stderr.close.assert_called_once_with()

    def test_ready_client_rejects_incomplete_or_incorrect_announcements(self):
        for line in (b'', b'READY', b'READY\r\n', b'NOT READY\n'):
            with self.subTest(line=line):
                self.child.reset_mock()
                self.child.stdout.readline.return_value = line
                with (
                    self.assertRaisesRegex(AssertionError, 'READY'),
                    ready_client(self.child, owner=False),
                ):
                    self.fail('unexpected readiness')
                self.child.kill.assert_called_once_with()
                self.child.wait.assert_called_once_with(timeout=5)

    def test_failed_read_does_not_skip_legacy_client_cleanup(self):
        self.child.stdout.readline.side_effect = OSError('owner pipe')
        with self.assertRaisesRegex(OSError, 'owner pipe'), ready_client(self.child, owner=False):
            self.fail('unexpected readiness')
        self.child.kill.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)
        self.child.stdout.close.assert_called_once_with()

    def test_incomplete_line_still_has_a_deadline_and_releases_the_game(self):
        events = []
        self.child.stdin.close.side_effect = lambda: events.append('eof')
        self.ends.killpg.side_effect = lambda *args: events.append('killpg')
        self.child.wait.side_effect = lambda **kwargs: events.append('wait')
        self.child.stdout.close.side_effect = lambda: events.append('close')
        with (
            patch(__name__ + '.signal') as signals,
            patch.object(threading, 'Thread') as reader,
            self.assertRaises(TimeoutError),
            ready_client(self.child, owner=True),
        ):
            self.fail('unexpected readiness')
        reader.return_value.join.assert_called_once_with(5)
        self.assertEqual(events, ['eof', 'killpg', 'wait', 'close'])
        self.ends.killpg.assert_called_once_with(self.child.pid, signals.SIGKILL)
        self.child.kill.assert_not_called()

    def test_legacy_client_killed_before_input_close(self):
        order = []
        self.child.stdin.close.side_effect = lambda: order.append('close')
        self.child.kill.side_effect = lambda: order.append('kill')
        finish_client(self.child, owner=False)
        self.assertEqual(order, ['kill', 'close'])
        self.child.wait.assert_called_once_with(timeout=5)
        self.child.stdout.close.assert_called_once_with()
        self.child.stderr.close.assert_called_once_with()

    def test_owner_group_cleanup_runs_even_if_input_close_fails(self):
        self.child.stdin.close.side_effect = OSError('pipe')
        with patch(__name__ + '.signal') as signals:
            with self.assertRaisesRegex(OSError, 'pipe'):
                finish_client(self.child, owner=True)
            self.ends.killpg.assert_called_once_with(self.child.pid, signals.SIGKILL)
        self.child.kill.assert_not_called()
        self.child.wait.assert_called_once_with(timeout=5)
        self.child.stdout.close.assert_called_once_with()
        self.child.stderr.close.assert_called_once_with()

    def test_reaped_owner_is_not_signalled_again(self):
        self.child.poll.return_value = 0
        finish_client(self.child, owner=True)
        self.ends.killpg.assert_not_called()
        self.child.kill.assert_not_called()
        self.child.wait.assert_not_called()
        self.child.stdin.close.assert_called_once_with()
        self.child.stdout.close.assert_called_once_with()
        self.child.stderr.close.assert_called_once_with()


@unittest.skipUnless(os.name == 'posix', 'POSIX descriptors required')
class LockTests(unittest.TestCase):
    def modes(self):
        return (True,) if sys.platform.startswith('sunos') else (False, True)

    def test_exclusion_unrelated_close_and_immediate_reentry(self):
        for record in self.modes():
            with (
                self.subTest(record=record),
                tempfile.TemporaryDirectory() as tmp,
                patch.object(locks, 'RECORD_LOCKS', record),
            ):
                path = Path(tmp) / 'lock'
                for _ in range(5):
                    with locks.file_lock(path):
                        fd = os.open(path, os.O_RDONLY)
                        os.close(fd)
                        with self.assertRaises(BlockingIOError):
                            locks.file_lock(path)
                locks.reap()
                self.assertFalse(locks._holders)

    def test_thread_waiter(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(locks, 'RECORD_LOCKS', True):
            path = Path(tmp) / 'lock'
            lease = locks.file_lock(path)
            entered = threading.Event()

            def wait():
                with locks.file_lock(path, nonblocking=False):
                    entered.set()

            worker = threading.Thread(target=wait)
            worker.start()
            try:
                self.assertFalse(entered.wait(0.15))
            finally:
                lease.close()
            worker.join(5)
            self.assertFalse(worker.is_alive())
            self.assertTrue(entered.is_set())

    def test_legacy_record_lock_interoperability(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(locks, 'RECORD_LOCKS', True):
            path = Path(tmp) / 'lock'
            path.touch(mode=0o600)
            code = (
                'import fcntl,sys; f=open(sys.argv[1],"r+b");'
                'fcntl.lockf(f,fcntl.LOCK_EX|fcntl.LOCK_NB);'
                'print("READY",flush=True);sys.stdin.buffer.read(1)'
            )
            old = subprocess.Popen(
                [sys.executable, '-c', code, str(path)],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            with ready_client(old, owner=False):
                with self.assertRaises(BlockingIOError):
                    locks.file_lock(path)
                old.stdin.write(b'X')
                old.stdin.flush()
                self.assertEqual(old.wait(timeout=5), 0)
                with locks.file_lock(path):
                    result = subprocess.run(
                        [sys.executable, '-c', code, str(path)],
                        input=b'X',
                        capture_output=True,
                        timeout=5,
                    )
                    self.assertNotEqual(result.returncode, 0)

    def test_waiting_holder_exits_on_lease_eof(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(locks, 'RECORD_LOCKS', True):
            path = Path(tmp) / 'lock'
            with locks.file_lock(path):
                with waiting_holder(path) as (child, answer):
                    self.assertEqual(child.wait(timeout=5), 0)
                    self.assertEqual(os.read(answer, 4), b'')

    def test_owner_group_death_preserves_explicit_exec_lease(self):
        for record in self.modes():
            with (
                self.subTest(record=record),
                tempfile.TemporaryDirectory() as tmp,
                patch.object(locks, 'RECORD_LOCKS', record),
            ):
                path = Path(tmp) / 'lock'
                owner = subprocess.Popen(
                    [
                        sys.executable,
                        __file__,
                        '--child',
                        'owner',
                        str(path),
                        'record' if record else 'native',
                    ],
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    start_new_session=True,
                )
                with ready_client(owner, owner=True):
                    os.killpg(owner.pid, signal.SIGKILL)
                    self.assertEqual(owner.wait(timeout=5), -signal.SIGKILL)
                    for _ in range(5):
                        with self.assertRaises(BlockingIOError):
                            locks.file_lock(path)
                        time.sleep(0.02)
                    owner.stdin.write(b'X')
                    owner.stdin.flush()
                    deadline = time.monotonic() + 5
                    while True:
                        try:
                            lease = locks.file_lock(path)
                            lease.close()
                            break
                        except BlockingIOError:
                            if time.monotonic() >= deadline:
                                raise
                            time.sleep(0.02)

    def test_namespace_metadata_validation_and_stable_inode(self):
        import transfer_spool

        with tempfile.TemporaryDirectory() as tmp, patch.object(locks, 'RECORD_LOCKS', True):
            root = Path(tmp)
            marker = root / locks.NAMESPACE_FILE
            outside = root / 'outside'
            outside.write_bytes(b'untouched')
            outside.chmod(0o600)
            for kind in ('symlink', 'hardlink', 'directory', 'public', 'payload'):
                with self.subTest(kind=kind):
                    if kind == 'symlink':
                        marker.symlink_to(outside)
                    elif kind == 'hardlink':
                        os.link(outside, marker)
                    elif kind == 'directory':
                        marker.mkdir()
                    else:
                        marker.touch(mode=0o600)
                        if kind == 'public':
                            marker.chmod(0o666)
                        else:
                            marker.write_bytes(b'payload')
                    with self.assertRaises((OSError, ValueError)):
                        locks.namespace_lock(root)
                    if marker.is_dir() and not marker.is_symlink():
                        marker.rmdir()
                    else:
                        marker.unlink()
                    self.assertEqual(outside.read_bytes(), b'untouched')
            outside.unlink()
            with locks.namespace_lock(root):
                inode = marker.stat().st_ino
            self.assertEqual(transfer_spool.manage(root, 'list'), [])
            for action in ('remove', 'restore'):
                with self.assertRaises(ValueError):
                    transfer_spool.manage(root, action, locks.NAMESPACE_FILE, True)
            self.assertEqual(marker.stat().st_ino, inode)
            self.assertEqual(list(root.iterdir()), [marker])

    def test_recovery_cleanup_and_protocol_name_do_not_replace_namespace(self):
        from test_zmodem_recovery import run, Ledger
        from test_zmodem_workflows import spool_contents
        from zmodem_connector import staged_file, TransferFailure
        import vault_zmodem

        with patch.object(locks, 'RECORD_LOCKS', True):
            run()  # Existing retry/metadata/active-lock/retention assertions.
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                with locks.namespace_lock(root):
                    inode = (root / locks.NAMESPACE_FILE).stat().st_ino

                class ReservedName:
                    def receive(self, directory, _input, _output, authorize):
                        authorize()
                        path = directory / locks.NAMESPACE_FILE
                        path.write_bytes(b'payload')
                        return staged_file(directory, required=True)

                member = Ledger()
                with self.assertRaises(TransferFailure):
                    vault_zmodem.runtime_receive(
                        member, ReservedName(), 'host', 2222, 'alice', root, description='test'
                    )
                self.assertEqual(member.records, {})
                self.assertEqual(spool_contents(root), [])
                self.assertEqual((root / locks.NAMESPACE_FILE).stat().st_ino, inode)


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--child':
        child_mode()
    else:
        unittest.main()
