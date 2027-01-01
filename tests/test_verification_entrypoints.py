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
from unittest.mock import Mock, call, patch

HERE = Path(__file__).resolve().parent


class TestDriverImports(unittest.TestCase):
    def test_loading_a_driver_never_uses_the_callers_command_line(self):
        for driver in (
            'activity_store',
            'upload_core',
            'userlog',
            'stage71_receipt',
            'doctor_runtime',
            'door_lock',
        ):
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


class DoorOwnerDriver(unittest.TestCase):
    def setUp(self):
        self.process = Mock()
        self.process.poll.return_value = None
        self.process.stdin.closed = False
        self.finish = runpy.run_path(str(HERE / 'test_door_lock.py'))['finish_owner']

    def test_eof_then_wait_without_killing(self):
        self.finish(self.process)
        self.process.stdin.close.assert_called_once_with()
        self.process.wait.assert_called_once_with(timeout=5)
        self.process.kill.assert_not_called()
        self.process.stdout.close.assert_called_once_with()

    def test_failure_to_send_eof_does_not_skip_reaping(self):
        self.process.stdin.close.side_effect = OSError('send EOF')
        with self.assertRaisesRegex(OSError, 'send EOF'):
            self.finish(self.process)
        self.process.kill.assert_called_once_with()
        self.process.wait.assert_called_once_with(timeout=5)
        self.process.stdout.close.assert_called_once_with()

    def test_timeout_forces_exit_without_an_unbounded_wait(self):
        self.process.wait.side_effect = [subprocess.TimeoutExpired('owner', 5), -9]
        self.finish(self.process)
        self.process.kill.assert_called_once_with()
        self.assertEqual(self.process.wait.call_args_list, [call(timeout=5), call(timeout=5)])
        self.process.stdout.close.assert_called_once_with()

    def test_exited_owner_only_needs_pipe_cleanup(self):
        self.process.poll.return_value = 1
        self.finish(self.process)
        self.process.stdin.close.assert_called_once_with()
        self.process.stdout.close.assert_called_once_with()
        self.process.wait.assert_not_called()
        self.process.kill.assert_not_called()


class DoctorRuntimeDriver(unittest.TestCase):
    def setUp(self):
        self.process = Mock()
        self.process.poll.return_value = None
        self.options = []
        self.marker = b'LISTEN 127.0.0.1 12345'
        self.reports = []

    def start(self, argv, *, cwd, stdout, stderr):
        binary, option, database, port = argv
        self.assertEqual(binary, str(Path(sys.executable).resolve()))
        self.assertEqual(port, '0')
        self.assertEqual(Path(database), cwd / 'liner.sqlite')
        self.assertEqual(stderr, subprocess.STDOUT)
        self.options.append(option)
        Path(database).write_bytes(b'test')
        stdout.write(self.marker)
        stdout.flush()
        return self.process

    def diagnose(self, argv, **kwargs):
        self.reports.append(argv)
        self.assertEqual(kwargs, dict(capture_output=True, text=True, timeout=60))
        stage = Path(argv[argv.index('--root') + 1])
        option = self.options[-1]
        config = stage / 'etc/liner-notes/liner-notes.env'
        self.assertIn(
            option + ' /var/lib/liner-notes/liner.sqlite 2222', config.read_text(encoding='utf-8')
        )
        return subprocess.CompletedProcess(argv, 0, '{"read_only":true}', '')

    def invoke(self, *args, diagnose=None):
        with (
            patch.object(sys, 'argv', ['runner', sys.executable, *args]),
            patch('subprocess.Popen', side_effect=self.start),
            patch('subprocess.run', side_effect=diagnose or self.diagnose),
            redirect_stdout(io.StringIO()),
        ):
            runpy.run_path(str(HERE / 'test_doctor_runtime.py'), run_name='__main__')

    def test_source_and_installed_diagnostics_keep_both_formats(self):
        for extra in ([], ['--doctor', sys.executable]):
            self.invoke(*extra)
            self.assertEqual(self.options[-2:], ['--database', '--database-structured'])
            for command in self.reports[-2:]:
                prefix = (
                    [str(Path(sys.executable).resolve())]
                    if extra
                    else [sys.executable, '-B', str(HERE.parent / 'scripts/doctor.py')]
                )
                self.assertEqual(command[: command.index('--root')], prefix)
                self.assertEqual(
                    command[-6:], ['--os', 'Linux', '--check-database', '--json', '--lang', 'en']
                )
        self.assertEqual(self.process.wait.call_args_list, [call(timeout=15)] * 4)
        self.process.kill.assert_not_called()

    def test_mutation_fails_even_if_doctor_claims_read_only(self):
        def change(argv, **kwargs):
            result = self.diagnose(argv, **kwargs)
            (Path(argv[argv.index('--root') + 1]) / 'unexpected').touch()
            return result

        with self.assertRaisesRegex(AssertionError, 'diagnosis changed'):
            self.invoke(diagnose=change)
        self.assertEqual(self.options, ['--database'])

    def test_early_exit_preserves_startup_evidence_and_skips_diagnostics(self):
        self.marker = b'no database'
        self.process.poll.return_value = 1
        with self.assertRaisesRegex(AssertionError, 'no database'):
            self.invoke()
        self.process.wait.assert_called_once_with(timeout=15)
        self.assertFalse(self.reports)

    def test_failed_termination_does_not_leave_a_running_bbs(self):
        self.process.terminate.side_effect = OSError('stop')
        with self.assertRaisesRegex(OSError, 'stop'):
            self.invoke()
        self.process.kill.assert_called_once_with()
        self.process.wait.assert_called_once_with(timeout=5)
        self.assertFalse(self.reports)

    def test_shutdown_timeout_limits_final_wait_and_still_fails(self):
        self.process.wait.side_effect = [subprocess.TimeoutExpired('runtime', 15), 0]
        with self.assertRaises(subprocess.TimeoutExpired):
            self.invoke()
        self.process.kill.assert_called_once_with()
        self.assertEqual(self.process.wait.call_args_list, [call(timeout=15), call(timeout=5)])
        self.assertFalse(self.reports)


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
