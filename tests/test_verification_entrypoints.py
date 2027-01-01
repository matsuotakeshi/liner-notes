"""Exercise individual test drivers without starting the BBS or transfer programs."""

from contextlib import redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import runpy
import subprocess
import sys
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent


class TestDriverImports(unittest.TestCase):
    def test_loading_a_driver_never_uses_the_callers_command_line(self):
        for driver in ('activity_store', 'upload_core', 'userlog', 'stage71_receipt'):
            with (
                self.subTest(driver=driver),
                patch.object(sys, 'argv', ['runner', 'other-program', 'other-argument']),
                patch(
                    'tempfile.TemporaryDirectory', side_effect=AssertionError('unexpected setup')
                ),
                patch('subprocess.Popen', side_effect=AssertionError('unexpected child')),
            ):
                runpy.run_path(str(HERE / f'test_{driver}.py'))

    def test_binary_failure_stops_each_storage_driver(self):
        for driver in ('activity_store', 'upload_core', 'userlog'):
            with (
                self.subTest(driver=driver),
                patch.object(sys, 'argv', ['runner', 'candidate']),
                patch(
                    'subprocess.run', side_effect=subprocess.CalledProcessError(1, 'candidate')
                ) as child,
            ):
                with self.assertRaises(subprocess.CalledProcessError):
                    runpy.run_path(str(HERE / f'test_{driver}.py'), run_name='__main__')
                child.assert_called_once()
                self.assertEqual(child.call_args.args[0][0], str(Path('candidate').resolve()))
                self.assertTrue(child.call_args.kwargs['check'])
                self.assertFalse(Path(child.call_args.args[0][1]).parent.exists())


class ResumeDriver(unittest.TestCase):
    def exercise(self, fault=None):
        receiver = Path(__file__).resolve()
        saved = dict(
            patch='crc32-lp64-v1', sha256=hashlib.sha256(receiver.read_bytes()).hexdigest()
        )
        output = io.StringIO()
        senders = []

        def launch(args, *, capture_output, text, timeout):
            self.assertTrue(capture_output and text)
            self.assertEqual(timeout, 45)
            self.assertEqual(args[2], str(receiver))
            self.assertEqual(args[4], '--receipt')
            path = Path(args[5])
            senders.append(args[3])
            if len(senders) == 3:
                if fault == 'damage':
                    path.write_bytes(b'broken')
                code = 2 if fault == 'usage' else 1
                err = (
                    'Traceback (most recent call last):' if fault == 'crash' else 'Transfer failed'
                )
                return subprocess.CompletedProcess(args, code, '', err)
            report = dict(sender_wire_bytes=123, payload_bytes=1048576)
            if len(senders) == 1:
                if fault == 'wrong receiver':
                    saved['sha256'] = '0' * 64
                path.write_text(json.dumps(saved), encoding='utf-8')
                report['receipt_status'] = 'created'
            else:
                if fault == 'rewrite':
                    path.write_bytes(path.read_bytes() + b' ')
                report['receipt_status'] = 'unchanged'
            return subprocess.CompletedProcess(args, 0, json.dumps(report), '')

        with (
            patch.object(sys, 'argv', ['runner', str(receiver), 'sender']),
            patch('subprocess.run', side_effect=launch),
            redirect_stdout(output),
        ):
            runpy.run_path(str(HERE / 'test_stage71_receipt.py'), run_name='__main__')
        self.assertEqual(senders, ['sender', 'sender', '/usr/bin/false'])
        self.assertIn('PASS real partial-file resume', output.getvalue())

    def test_created_reused_then_rejected(self):
        self.exercise()

    def test_inconsistent_receipt_or_unrelated_failure_cannot_pass(self):
        for fault, message in (
            ('wrong receiver', 'wrong receiver receipt'),
            ('rewrite', 'receipt changed on reuse'),
            ('usage', 'unexpected checker result'),
            ('crash', 'checker crashed'),
            ('damage', 'receipt changed on failure'),
        ):
            with self.subTest(fault=fault), self.assertRaisesRegex(AssertionError, message):
                self.exercise(fault)


if __name__ == '__main__':
    unittest.main()
