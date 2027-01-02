"""Receipt publication retains native flock and works with Solaris leases."""

from concurrent.futures import ThreadPoolExecutor
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('resumecheck', ROOT / 'ports/test-resume.py')
receipt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(receipt)
locks = receipt.posix_locks
FIRST = dict(patch='crc32-lp64-v1', sha256='a' * 64)
SECOND = dict(FIRST, sha256='b' * 64)


class ResumePeers(unittest.TestCase):
    def setUp(self):
        self.sa, self.sb, self.ra, self.rb = (Mock() for _ in range(4))
        self.tx, self.rx = Mock(), Mock()
        for proc in (self.tx, self.rx):
            proc.poll.return_value = None
            proc.wait.return_value = 0
        self.socket = Mock()
        self.socket.socketpair.side_effect = [(self.sa, self.sb), (self.ra, self.rb)]
        self.process = Mock()
        self.process.Popen.side_effect = [self.tx, self.rx]
        self.io = Mock()
        self.io.select.side_effect = OSError('relay')
        for change in (
            patch.object(receipt, 'socket', self.socket),
            patch.object(receipt, 'subprocess', self.process),
            patch.object(receipt, 'select', self.io),
        ):
            change.start()
            self.addCleanup(change.stop)

    def check(self):
        return receipt.check(__file__, __file__)

    def assert_closed(self, *workers):
        for channel in (self.sa, self.sb, self.ra, self.rb):
            channel.close.assert_called_once_with()
        for proc in workers:
            proc.kill.assert_called_once_with()
            proc.wait.assert_called_once_with(timeout=5)

    def test_success_counts_only_sender_bytes_and_releases_every_endpoint(self):
        def launch(args, *, cwd, **kwargs):
            if cwd.name == 'send':
                return self.tx
            partial = cwd / 'sample.bin'
            self.assertEqual(partial.stat().st_size, 786432)
            partial.write_bytes((cwd.parent / 'send' / 'sample.bin').read_bytes())
            return self.rx

        self.process.Popen.side_effect = launch
        self.sa.recv.return_value = b'data'
        self.ra.recv.return_value = b'ack'
        self.sa.send.return_value = 3
        self.ra.send.return_value = 4
        self.io.select.side_effect = [([self.sa, self.ra], [], []), ([], [self.ra, self.sa], [])]
        self.tx.poll.side_effect = lambda: 0 if self.io.select.called else None
        self.rx.poll.return_value = 0
        self.tx.wait.return_value = self.rx.wait.return_value = 0
        saved, report = self.check()
        self.assertEqual(report['sender_wire_bytes'], 4)
        self.assertEqual(report['payload_bytes'], 1048576)
        self.assertEqual(saved['patch'], 'crc32-lp64-v1')
        self.assert_closed()
        self.tx.kill.assert_not_called()
        self.rx.kill.assert_not_called()

    def test_second_socketpair_failure(self):
        self.socket.socketpair.side_effect = [(self.sa, self.sb), OSError('pair')]
        with self.assertRaisesRegex(OSError, 'pair'):
            self.check()
        self.sa.close.assert_called_once_with()
        self.sb.close.assert_called_once_with()
        self.process.Popen.assert_not_called()

    def test_sender_start_failure(self):
        self.process.Popen.side_effect = OSError('sender')
        with self.assertRaisesRegex(OSError, 'sender'):
            self.check()
        self.assert_closed()

    def test_receiver_start_failure(self):
        self.process.Popen.side_effect = [self.tx, OSError('receiver')]
        with self.assertRaisesRegex(OSError, 'receiver'):
            self.check()
        self.assert_closed(self.tx)

    def test_child_endpoint_close_failure(self):
        self.sb.close.side_effect = OSError('close')
        with self.assertRaisesRegex(OSError, 'close'):
            self.check()
        self.assert_closed(self.tx, self.rx)

    def test_nonblocking_setup_failure(self):
        self.ra.setblocking.side_effect = OSError('nonblocking')
        with self.assertRaisesRegex(OSError, 'nonblocking'):
            self.check()
        self.assert_closed(self.tx, self.rx)

    def test_failed_relay_reaps_both_peers(self):
        with self.assertRaisesRegex(OSError, 'relay'):
            self.check()
        self.assert_closed(self.tx, self.rx)

    def test_termination_error_still_joins_and_releases_the_other_peer(self):
        self.rx.kill.side_effect = OSError('kill')
        with self.assertRaisesRegex(OSError, 'kill'):
            self.check()
        self.assert_closed(self.tx, self.rx)

    def test_wait_failure_does_not_abandon_other_child(self):
        self.rx.wait.side_effect = subprocess.TimeoutExpired('rx', 5)
        with self.assertRaises(subprocess.TimeoutExpired):
            self.check()
        self.assert_closed(self.tx, self.rx)

    def test_finished_peers_are_not_killed_on_transfer_failure(self):
        self.tx.poll.return_value = self.rx.poll.return_value = 0
        self.rx.wait.return_value = 1
        with self.assertRaisesRegex(ValueError, 'Transfer failed'):
            self.check()
        self.assert_closed()
        self.tx.kill.assert_not_called()
        self.rx.kill.assert_not_called()


@unittest.skipUnless(os.name == 'posix', 'POSIX descriptors required')
class ReceiptTests(unittest.TestCase):
    def modes(self):
        return (True,) if sys.platform.startswith('sunos') else (False, True)

    def test_atomic_update_backup_and_reuse(self):
        for record in self.modes():
            with (
                self.subTest(record=record),
                tempfile.TemporaryDirectory() as tmp,
                patch.object(locks, 'RECORD_LOCKS', record),
            ):
                root = Path(tmp)
                path = root / 'receipt.json'
                self.assertEqual(receipt.save_receipt(path, FIRST), 'created')
                original = path.read_bytes()
                self.assertEqual(receipt.save_receipt(path, FIRST), 'unchanged')
                with patch.object(receipt.os, 'replace', side_effect=OSError('injected')):
                    with self.assertRaises(OSError):
                        receipt.save_receipt(path, SECOND)
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(receipt.save_receipt(path, SECOND), 'updated')
                self.assertEqual(json.loads(path.read_bytes()), SECOND)
                self.assertTrue(
                    all(p.read_bytes() == original for p in root.glob('receipt.json.bak-*'))
                )
                self.assertFalse(list(root.glob('.resume-*')))
                self.assertEqual(path.stat().st_mode & 0o777, 0o600)
                if record:
                    lock = root / locks.NAMESPACE_FILE
                    inode = lock.stat().st_ino
                    self.assertEqual(lock.read_bytes(), b'')
                    self.assertEqual(receipt.save_receipt(path, SECOND), 'unchanged')
                    self.assertEqual(lock.stat().st_ino, inode)

    def test_concurrent_publication_serializes(self):
        for record in self.modes():
            with (
                self.subTest(record=record),
                tempfile.TemporaryDirectory() as tmp,
                patch.object(locks, 'RECORD_LOCKS', record),
            ):
                path = Path(tmp) / 'receipt.json'
                with ThreadPoolExecutor(max_workers=2) as pool:
                    results = list(pool.map(lambda _: receipt.save_receipt(path, FIRST), range(2)))
                self.assertEqual(sorted(results), ['created', 'unchanged'])
                self.assertEqual(json.loads(path.read_bytes()), FIRST)
                self.assertFalse(list(Path(tmp).glob('*.bak-*')))

    def test_unsafe_record_namespace_is_rejected_unchanged(self):
        for kind in ('symlink', 'hardlink', 'public', 'payload'):
            with (
                self.subTest(kind=kind),
                tempfile.TemporaryDirectory() as tmp,
                patch.object(locks, 'RECORD_LOCKS', True),
            ):
                root = Path(tmp)
                path = root / 'receipt.json'
                lock = root / locks.NAMESPACE_FILE
                path.write_text('previous')
                path.chmod(0o600)
                target = root / 'private'
                target.write_text('preserve')
                target.chmod(0o600)
                if kind == 'symlink':
                    lock.symlink_to(target)
                elif kind == 'hardlink':
                    os.link(target, lock)
                else:
                    lock.write_bytes(b'data' if kind == 'payload' else b'')
                    lock.chmod(0o666 if kind == 'public' else 0o600)
                with self.assertRaises((OSError, ValueError)):
                    receipt.save_receipt(path, FIRST)
                self.assertEqual(path.read_text(), 'previous')
                self.assertEqual(target.read_text(), 'preserve')
                self.assertFalse(list(root.glob('.resume-*')))

    def test_reserved_name_cannot_replace_lock(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(locks, 'RECORD_LOCKS', True):
            path = Path(tmp) / locks.NAMESPACE_FILE
            with self.assertRaises(ValueError):
                receipt.save_receipt(path, FIRST)
            self.assertFalse(path.exists())
            with locks.namespace_lock(tmp):
                inode = path.stat().st_ino
            with self.assertRaises(ValueError):
                receipt.save_receipt(path, FIRST)
            self.assertEqual(path.stat().st_ino, inode)
            self.assertEqual(path.read_bytes(), b'')

    def test_installed_script_import_is_independent_of_working_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            scripts = root / 'share/liner-notes/scripts'
            scripts.mkdir(parents=True)
            tool = scripts / 'check-resume.py'
            shutil.copyfile(ROOT / 'ports/test-resume.py', tool)
            shutil.copyfile(ROOT / 'scripts/posix_locks.py', scripts / 'posix_locks.py')
            result = subprocess.run(
                [sys.executable, '-I', str(tool), '--help'],
                cwd=root,
                capture_output=True,
                text=True,
                timeout=10,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            code = "import runpy,sys;d=runpy.run_path(sys.argv[1]);d['posix_locks'].RECORD_LOCKS=True;print(d['save_receipt'](sys.argv[2],{'ok':True}))"
            result = subprocess.run(
                [sys.executable, '-I', '-c', code, str(tool), str(root / 'receipt.json')],
                cwd=root,
                capture_output=True,
                text=True,
                timeout=10,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), 'created')
            self.assertEqual(json.loads((root / 'receipt.json').read_text()), {'ok': True})


if __name__ == '__main__':
    unittest.main()
