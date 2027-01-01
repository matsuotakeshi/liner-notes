"""Offline boundaries for deployment command records and archive receipts."""

import hashlib
import io
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from test_deployment import policy, release
import deploy_backup_store
import deploy_host


class CommandResult(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.log = Path(temporary.name) / 'command-test.log'
        self.enterContext(patch.object(deploy_host, 'COMMAND_LOG', self.log))
        self.run_command = self.enterContext(patch('deploy_host.subprocess.run'))
        self.argv = ['fixture', 'private argument']
        self.sync = self.enterContext(patch('deploy_host.os.fsync'))
        # Model a root-owned private descriptor on a disposable regular file.
        self.info = SimpleNamespace(st_mode=stat.S_IFREG | 0o600, st_uid=0)
        self.enterContext(patch('deploy_host.os.fstat', return_value=self.info))
        if not hasattr(os, 'O_NOFOLLOW'):
            self.enterContext(patch.object(os, 'O_NOFOLLOW', 0, create=True))

    def record(self):
        self.sync.assert_called_once()
        result = json.loads(self.log.read_text(encoding='utf8'))
        self.assertEqual(set(result), {'time', 'program', 'returncode', 'stdout', 'stderr'})
        self.assertEqual(result['program'], self.argv[0])
        return result

    def test_private_log_is_bounded_but_caller_gets_full_output(self):
        data = b'prefix' + b'y' * 65536
        self.run_command.return_value = subprocess.CompletedProcess(self.argv, 3, data, b'err')
        result = deploy_host.command(
            self.argv, accepted=(0, 3), input=b'private data', with_status=True
        )
        self.assertEqual(result, (3, data.decode()))
        record = self.record()
        self.assertEqual(record['stdout'], 'y' * 65536)
        self.assertEqual(record['stderr'], 'err')
        self.assertNotIn('private', json.dumps(record))
        self.assertEqual(self.run_command.call_args.kwargs['umask'], -1)

    def test_timeout_is_recorded_before_closed_error(self):
        self.run_command.side_effect = subprocess.TimeoutExpired(
            self.argv, 1800, output=b'partial', stderr=b'error'
        )
        with self.assertRaisesRegex(ValueError, '^Restricted host command failed$'):
            deploy_host.command(self.argv)
        record = self.record()
        self.assertEqual(record['returncode'], -1)
        self.assertEqual(record['stdout'], 'partial')
        self.assertEqual(record['stderr'], 'error\nRestricted command timed out')

    def test_launch_error_does_not_log_exception_details(self):
        self.run_command.side_effect = OSError('private details')
        with self.assertRaisesRegex(ValueError, '^Restricted host command failed$'):
            deploy_host.command(self.argv)
        self.assertEqual(self.record()['stderr'], 'Restricted command could not start')

    def test_invalid_utf8_is_replaced_only_in_local_log(self):
        self.run_command.return_value = subprocess.CompletedProcess(self.argv, 0, b'\xff', b'')
        with self.assertRaises(UnicodeDecodeError):
            deploy_host.command(self.argv)
        self.assertEqual(self.record()['stdout'], '\ufffd')

    def test_unsafe_log_permissions_block_success(self):
        self.info.st_mode |= 0o040
        self.run_command.return_value = subprocess.CompletedProcess(self.argv, 0, b'ok', b'')
        with self.assertRaisesRegex(ValueError, 'permissions are invalid'):
            deploy_host.command(self.argv)
        self.sync.assert_not_called()
        self.assertEqual(self.log.read_bytes(), b'')


class BackupReceipt(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.data = b'test archive content'
        self.meta = {
            'id': policy.TARGETS[0] + '-' + policy.transaction_id(release()),
            'sha256': hashlib.sha256(self.data).hexdigest(),
            'size': len(self.data),
        }
        self.pending = self.root / (self.meta['id'] + '.incoming')
        self.saved = self.root / (self.meta['id'] + '.tar')

    def test_invalid_size_never_reads_the_stream(self):
        stream = Mock()
        for size in (True, 0, -1, 16 * 1024**4 + 1):
            with self.subTest(size=size), self.assertRaisesRegex(ValueError, 'Invalid backup size'):
                deploy_backup_store.receive(dict(self.meta, size=size), stream, self.root)
        stream.read.assert_not_called()
        self.assertFalse(self.pending.exists())

    @unittest.skipUnless(os.name == 'posix', 'Requires a private POSIX directory')
    def test_incomplete_or_oversized_input_never_becomes_archive(self):
        for payload in (self.data[:-1], self.data + b'!'):
            with self.subTest(size=len(payload)), self.assertRaises(ValueError):
                deploy_backup_store.receive(self.meta, io.BytesIO(payload), self.root)
            self.assertFalse(self.pending.exists())
            self.assertFalse(self.saved.exists())

    @unittest.skipUnless(os.name == 'posix', 'Requires a private POSIX directory')
    def test_busy_receiver_never_removes_another_transfer(self):
        self.pending.write_bytes(b'other')
        with self.assertRaises(FileExistsError):
            deploy_backup_store.receive(self.meta, io.BytesIO(self.data), self.root)
        self.assertEqual(self.pending.read_bytes(), b'other')
        self.assertFalse(self.saved.exists())

    @unittest.skipUnless(os.name == 'posix', 'Requires a private POSIX directory')
    def test_failed_sync_or_link_cleans_only_private_copy(self):
        for stage in ('fsync', 'link'):
            with self.subTest(stage=stage), patch.object(os, stage, side_effect=OSError(stage)):
                with self.assertRaisesRegex(OSError, stage):
                    deploy_backup_store.receive(self.meta, io.BytesIO(self.data), self.root)
            self.assertFalse(self.pending.exists())
            self.assertFalse(self.saved.exists())

    @unittest.skipUnless(os.name == 'posix', 'Requires a private POSIX directory')
    def test_second_transfer_must_be_consumed_even_when_target_matches(self):
        self.saved.write_bytes(self.data)
        stream = io.BytesIO(b'x' * len(self.data))
        with self.assertRaisesRegex(ValueError, 'transfer checksum mismatch'):
            deploy_backup_store.receive(self.meta, stream, self.root)
        self.assertEqual(stream.tell(), len(self.data))
        self.assertFalse(self.pending.exists())
        self.assertEqual(self.saved.read_bytes(), self.data)


if __name__ == '__main__':
    unittest.main()
