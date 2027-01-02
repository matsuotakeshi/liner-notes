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

import test_door_lock as door
import test_mmm_services as mmm
import test_telnet_client as native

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


class BackupLockProbeTests(unittest.TestCase):
    def setUp(self):
        with patch.object(sys, 'path', sys.path.copy()):
            import test_maintenance
        self.fixture = test_maintenance
        self.child = Mock(returncode=0)
        self.child.poll.return_value = None
        self.child.stdout.readline.return_value = 'LOCKED\n'
        self.backup = Mock(side_effect=ValueError('busy'))

    def invoke(self):
        with (
            patch('subprocess.Popen', return_value=self.child) as launch,
            patch.object(self.fixture.tool, 'backup', self.backup),
            patch.object(Path, 'exists', return_value=False),
        ):
            self.fixture.check_busy_source(Path('scratch'), Path('data'))
        self.assertEqual(launch.call_args.args[0][-1], str(Path('data/members')))
        self.assertEqual(
            launch.call_args.kwargs, dict(stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        )

    def test_busy_source_requires_rejection_and_normal_unlock(self):
        self.invoke()
        self.backup.assert_called_once_with(
            Path('data'), 'board', 'members', Path('scratch/busy.tar.gz')
        )
        self.child.communicate.assert_called_once_with('\n', timeout=10)
        self.child.kill.assert_not_called()

    def test_failed_backup_assertion_still_releases_lock(self):
        self.backup.side_effect = None
        with self.assertRaises(AssertionError):
            self.invoke()
        self.child.communicate.assert_called_once_with('\n', timeout=10)
        self.child.kill.assert_not_called()

    def test_nonzero_exit_after_unlock_is_not_success(self):
        self.child.returncode = 1
        with self.assertRaisesRegex(AssertionError, 'lock holder'):
            self.invoke()
        self.child.communicate.assert_called_once_with('\n', timeout=10)
        self.child.kill.assert_not_called()

    def test_blocked_lock_announcement_aborts_before_backup(self):
        with patch('threading.Thread') as reader, self.assertRaises(TimeoutError):
            self.invoke()
        reader.return_value.join.assert_called_once_with(30)
        self.backup.assert_not_called()
        self.child.communicate.assert_not_called()
        self.child.kill.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)
        self.child.stdin.close.assert_called_once_with()
        self.child.stdout.close.assert_called_once_with()

    def test_unlock_failure_still_closes_pipes_and_reaps_child(self):
        for failure in (subprocess.TimeoutExpired('lock', 10), BrokenPipeError('write')):
            self.child.reset_mock()
            self.child.communicate.side_effect = failure
            with self.subTest(failure=failure), self.assertRaises(type(failure)) as caught:
                self.invoke()
            self.assertIs(caught.exception, failure)
            self.child.kill.assert_called_once_with()
            self.child.wait.assert_called_once_with(timeout=5)
            self.child.stdin.close.assert_called_once_with()
            self.child.stdout.close.assert_called_once_with()


class InstalledServiceTests(unittest.TestCase):
    def setUp(self):
        self.pwd = Mock()
        self.pwd.getpwnam.return_value = Mock(pw_uid=123, pw_gid=456)
        self.telnet = Mock()
        self.client = self.telnet.Client.return_value
        self.client.cmd.return_value = b'PONG\r\n'
        self.child = Mock(returncode=0)
        self.child.stdout.readline.return_value = b'LISTEN 127.0.0.1 2222\n'
        self.child.poll.return_value = None
        self.child.stderr.read.side_effect = self.read_errors
        self.output = io.StringIO()
        self.options = 'OTHER=1\nLINER_NOTES_OPTIONS="--menu --bind 127.0.0.1 2222"\n'

    def read_errors(self):
        self.assertTrue(self.child.wait.called, 'stderr read before stopping child')
        return b'startup error'

    def invoke(self, *, main=True, database=True):
        with (
            patch.dict(sys.modules, {'pwd': self.pwd, 'test_telnet': self.telnet}),
            patch.object(Path, 'mkdir', autospec=True) as mkdir,
            patch.object(Path, 'read_text', autospec=True, return_value=self.options) as read,
            patch.object(Path, 'is_file', autospec=True, return_value=database) as exists,
            patch('os.chown', create=True) as chown,
            patch('subprocess.Popen', return_value=self.child) as launch,
            redirect_stdout(self.output),
        ):
            runpy.run_path(
                str(HERE / 'test_linux_service.py'), run_name='__main__' if main else 'driver'
            )
        if not main:
            for action in [
                self.pwd.getpwnam,
                mkdir,
                chown,
                read,
                launch,
                self.telnet.Client,
                exists,
            ]:
                action.assert_not_called()
            return
        self.pwd.getpwnam.assert_called_once_with('liner_notes')
        dirs = [Path('/var/lib/liner-notes'), Path('/var/log/liner-notes')]
        self.assertEqual(mkdir.call_args_list, [call(p, mode=0o700, exist_ok=True) for p in dirs])
        self.assertEqual(chown.call_args_list, [call(p, 123, 456) for p in dirs])
        read.assert_called_once_with(Path('/etc/liner-notes/liner-notes.env'))
        launch.assert_called_once_with(
            ['/usr/local/sbin/liner-notes', '--menu', '--bind', '127.0.0.1', '2222'],
            cwd='/var/lib/liner-notes',
            user=123,
            group=456,
            extra_groups=[],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        exists.assert_called_once_with(Path('/var/lib/liner-notes/liner.sqlite'))

    def test_import_does_not_touch_service_or_accounts(self):
        self.invoke(main=False)
        self.assertEqual(self.output.getvalue(), '')

    def test_installed_options_and_service_identity(self):
        self.invoke()
        self.telnet.Client.assert_called_once_with(2222)
        self.assertEqual(self.client.method_calls, [call.until(), call.cmd('PING'), call.close()])
        self.child.wait.assert_called_once_with(timeout=10)
        self.child.kill.assert_not_called()
        self.child.stdout.close.assert_called_once_with()
        self.child.stderr.close.assert_called_once_with()
        self.assertIn('PASS installed Linux service', self.output.getvalue())

    def test_wrong_listener_cannot_be_a_prefix_match_or_block_on_stderr(self):
        for port in ('22220', '2223'):
            self.telnet.reset_mock()
            self.child.reset_mock()
            self.child.stdout.readline.return_value = f'LISTEN 127.0.0.1 {port}\n'.encode()
            with self.subTest(port=port), self.assertRaisesRegex(AssertionError, 'startup error'):
                self.invoke()
            self.telnet.Client.assert_not_called()
            self.child.wait.assert_called_once_with(timeout=10)

    def test_missing_readiness_is_bounded(self):
        with patch('threading.Thread') as reader, self.assertRaises(TimeoutError):
            self.invoke()
        reader.return_value.join.assert_called_once_with(60)
        self.child.wait.assert_called_once_with(timeout=10)
        self.telnet.Client.assert_not_called()

    def test_failed_read_propagates_after_shutdown(self):
        self.child.stdout.readline.side_effect = OSError('read')
        with self.assertRaisesRegex(OSError, 'read'):
            self.invoke()
        self.child.wait.assert_called_once_with(timeout=10)
        self.telnet.Client.assert_not_called()

    def test_bad_ping_still_closes_telnet_and_service(self):
        self.client.cmd.return_value = b'failed'
        with self.assertRaises(AssertionError):
            self.invoke()
        self.client.close.assert_called_once_with()
        self.child.terminate.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=10)
        self.child.stdout.close.assert_called_once_with()

    def test_failed_stop_is_reaped_without_reporting_success(self):
        for failure in (OSError('stop'), subprocess.TimeoutExpired('service', 10)):
            self.child.reset_mock()
            if isinstance(failure, OSError):
                self.child.terminate.side_effect = failure
            else:
                self.child.terminate.side_effect = None
                self.child.wait.side_effect = [failure, -9]
            with self.subTest(failure=failure), self.assertRaises(type(failure)):
                self.invoke()
            self.child.kill.assert_called_once_with()
            self.child.wait.assert_called_with(timeout=5)
            self.child.stderr.close.assert_called_once_with()
        self.assertEqual(self.output.getvalue(), '')

    def test_exit_code_and_created_database_remain_mandatory(self):
        for status, database in ((1, True), (0, False)):
            self.child.returncode = status
            with self.subTest(status=status), self.assertRaises(AssertionError):
                self.invoke(database=database)
        self.assertEqual(self.output.getvalue(), '')


class NativeTelnetCleanup(unittest.TestCase):
    def setUp(self):
        self.host = Mock(WNOHANG=1)
        self.clock = Mock()
        self.clock.monotonic.side_effect = [0, 5, 6, 11]
        for change in (
            patch.object(native, 'os', self.host),
            patch.object(native, 'time', self.clock),
            patch.object(native, 'signal', Mock(SIGTERM=15, SIGKILL=9)),
        ):
            change.start()
            self.addCleanup(change.stop)

    def test_already_exited_client_still_gets_reaped(self):
        self.host.kill.side_effect = ProcessLookupError()
        self.host.waitpid.return_value = (47, 0)
        native._reap_client(47, 10)
        self.assertEqual(
            self.host.mock_calls,
            [call.close(10), call.kill(47, 15), call.waitpid(47, 1)],
        )

    def test_descriptor_failure_still_terminates_and_waits(self):
        self.host.close.side_effect = OSError('close')
        self.host.waitpid.return_value = (47, 0)
        with self.assertRaisesRegex(OSError, 'close'):
            native._reap_client(47, 10)
        self.host.close.assert_called_once_with(10)
        self.host.kill.assert_called_once_with(47, 15)
        self.host.waitpid.assert_called_once_with(47, 1)

    def test_unresponsive_client_does_not_hide_stop_timeout(self):
        self.host.waitpid.side_effect = [(0, 0), (0, 0), (47, 9)]
        with self.assertRaises(TimeoutError):
            native._reap_client(47, 10)
        self.assertEqual(self.host.kill.call_args_list, [call(47, 15), call(47, 9)])
        self.assertEqual(self.host.waitpid.call_args_list, [call(47, 1)] * 3)

    def test_normal_exit_after_one_poll_does_not_escalate(self):
        self.clock.monotonic.side_effect = [0, 0.1]
        self.host.waitpid.side_effect = [(0, 0), (47, 0)]
        native._reap_client(47, 10)
        self.host.kill.assert_called_once_with(47, 15)
        self.assertEqual(self.host.waitpid.call_count, 2)
        self.clock.sleep.assert_called_once()

    def test_late_exit_prevents_second_signal(self):
        self.host.waitpid.side_effect = [(0, 0), (47, 0)]
        with self.assertRaises(TimeoutError):
            native._reap_client(47, 10)
        self.host.kill.assert_called_once_with(47, 15)

    def test_forced_wait_is_bounded_too(self):
        self.host.waitpid.return_value = (0, 0)
        with self.assertRaises(TimeoutError):
            native._reap_client(47, 10)
        self.assertEqual(self.host.kill.call_args_list, [call(47, 15), call(47, 9)])
        self.assertEqual(self.host.waitpid.call_count, 3)

    def test_interrupted_wait_propagates_after_collection(self):
        error = KeyboardInterrupt()
        self.host.waitpid.side_effect = [error, (0, 0), (47, 9)]
        with self.assertRaises(KeyboardInterrupt) as raised:
            native._reap_client(47, 10)
        self.assertIs(raised.exception, error)
        self.assertEqual(self.host.kill.call_args_list, [call(47, 15), call(47, 9)])
        self.assertEqual(self.host.waitpid.call_count, 3)

    def test_no_longer_our_child_never_receives_another_signal(self):
        self.host.waitpid.side_effect = ChildProcessError()
        with self.assertRaises(ChildProcessError):
            native._reap_client(47, 10)
        self.host.kill.assert_called_once_with(47, 15)
        self.host.waitpid.assert_called_once_with(47, 1)


class DoorOwnerReadiness(unittest.TestCase):
    def setUp(self):
        self.owner = Mock(pid=47)
        self.owner.stdin = io.StringIO()
        self.owner.stdout = io.StringIO('READY\n')
        self.owner.poll.return_value = None
        self.owner.wait.return_value = 0
        self.installed = Mock()

    def check(self):
        directory = Path('fixture')
        helper = directory / 'helper'
        with (
            patch.object(door, 'build_helper', return_value=helper),
            patch.object(door, 'build_owner', return_value=directory / 'owner'),
            patch.object(subprocess, 'Popen', return_value=self.owner),
            patch.object(door, 'check_installed', self.installed),
            patch.object(door, 'Path') as proc,
            patch.object(door, 'vmsize', side_effect=[1024 * 1024, 128 * 1024 - 1]) as size,
            redirect_stdout(io.StringIO()),
        ):
            proc.return_value.read_text.return_value = '48\n'
            proc.return_value.resolve.return_value = helper.resolve()
            proc.return_value.exists.return_value = False
            door.check_large_owner(directory)
        self.assertEqual(size.call_args_list, [call(47), call(48)])

    def test_ready_owner_releases_holder_before_installed_checks(self):
        self.owner.poll.return_value = 0
        self.check()
        self.owner.wait.assert_called_once_with(timeout=5)
        self.assertTrue(self.owner.stdout.closed and self.owner.stdin.closed)
        self.installed.assert_called_once()

    def test_partial_readiness_is_not_enough(self):
        self.owner.stdout = io.StringIO('READY')
        with self.assertRaises(AssertionError):
            self.check()
        self.owner.wait.assert_called_once_with(timeout=5)
        self.installed.assert_not_called()

    def test_readiness_timeout_still_sends_eof_before_pipe_close(self):
        def wait(timeout):
            self.assertTrue(self.owner.stdin.closed)
            self.assertFalse(self.owner.stdout.closed)
            return 0

        self.owner.wait.side_effect = wait
        with (
            patch.object(
                door, 'read_peer_line', side_effect=TimeoutError('startup'), create=True
            ) as read,
            self.assertRaisesRegex(TimeoutError, 'startup'),
        ):
            self.check()
        read.assert_called_once_with(self.owner.stdout, timeout=30)
        self.owner.wait.assert_called_once_with(timeout=5)
        self.assertTrue(self.owner.stdout.closed)
        self.installed.assert_not_called()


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


class TerminalPreferenceDriver(unittest.TestCase):
    def setUp(self):
        self.servers = [Mock(port=n) for n in (10, 20, 30)]
        self.raw = [Mock() for _ in range(8)]
        self.terms = [Mock() for _ in range(4)]
        for client, language in zip(self.terms, ('ja', 'en', 'ja', 'en')):
            client.cmd.return_value = f'LANG {language}  SIZE 100 30'.encode()
        self.output = io.StringIO()

    def exercise(self, profile):
        with (
            patch.object(mmm, 'Server', side_effect=self.servers) as start,
            patch.object(mmm, 'RawClient', side_effect=self.raw) as raw,
            patch.object(mmm, 'Client', side_effect=self.terms) as term,
            patch.object(mmm, 'auth'),
            patch.object(mmm, 'login'),
            patch.object(mmm, 'disconnected'),
            redirect_stdout(self.output),
        ):
            mmm.check_terminal_preferences('runtime', profile)
        self.assertEqual(raw.call_args_list, [call(10)] * 4 + [call(30)] * 4)
        self.assertEqual(term.call_args_list, [call(20)] * 4)
        options = [item.kwargs['options'] for item in start.call_args_list]
        self.assertEqual(options[0], options[2])
        self.assertEqual(
            options[1], options[0] + ['--ui-default', profile, '--ui-allow', 'rtbbs,' + profile]
        )

    def test_restart_checks_language_and_pager_independently(self):
        self.exercise('mash')
        for index, pair in enumerate(('ja ON', 'en OFF', 'ja OFF', 'en ON')):
            final = self.raw[4 + index]
            final.expect.assert_any_call(b'PREFS STORED ' + pair.encode())
            final.expect.assert_any_call(b'PAGER ' + pair.split()[1].encode())
            self.terms[index].send.assert_called_once_with(b'off\r\n')
        for resource in self.servers + self.raw + self.terms:
            resource.close.assert_called_once_with()
        self.assertIn('PASS: mash', self.output.getvalue())

    def test_bad_load_stops_before_restart_and_closes_active_pair(self):
        self.terms[2].cmd.side_effect = lambda command, marker: (
            b'LANG en  SIZE 100 30' if command == 'load' else b'LANG ja  SIZE 100 30'
        )
        with self.assertRaises(AssertionError) as error:
            self.exercise('mmm')
        self.assertEqual(error.exception.args, (('mmm', 'carol', 'ja'),))
        self.terms[2].close.assert_called_once_with()
        self.servers[1].close.assert_called_once_with()
        self.raw[4].send.assert_not_called()
        self.assertNotIn('PASS', self.output.getvalue())

    def test_last_reader_failure_does_not_report_success(self):
        self.raw[-1].expect.side_effect = [None, AssertionError('pager')]
        with self.assertRaisesRegex(AssertionError, 'pager'):
            self.exercise('mmm')
        self.raw[-1].close.assert_called_once_with()
        self.servers[-1].close.assert_called_once_with()
        self.assertNotIn('PASS', self.output.getvalue())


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
