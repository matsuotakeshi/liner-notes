"""Small boundary/packaging checks; real encrypted connections are tested separately."""

from pathlib import Path
import base64
import hashlib
import importlib.util
import contextlib
import io
import os
import subprocess
import sys
import unittest
from unittest.mock import Mock, call, patch

import ssh_openssh
from ssh_screen import Screen, MAIL_PROMPT
from ssh_openssh import pty_ping
from test_session_boundaries import tokens

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location(
    'fingerprint', ROOT / 'scripts/ssh-key-fingerprint.py'
)
fingerprint = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fingerprint)


class ScriptedChannel:
    def __init__(self, chunks):
        self.chunks = iter(chunks)
        self.sent = []

    def settimeout(self, seconds):
        self.timeout = seconds

    def sendall(self, data):
        self.sent.append(data)

    def recv(self, size):
        try:
            return next(self.chunks)
        except StopIteration:
            raise TimeoutError('no further test data')


class SshScreenTests(unittest.TestCase):
    notice = (
        b'\r\n1 new mail message(s) arrived. Use MAIL to check your mailbox.\r\n'
        b'MAIN [bob | Board 1 | Article 0] > '
    )
    mail = (
        b'MAIL READ 1\r\nMail 1  From:alice To:bob Read:1 Reply-to:0\r\n'
        b'Subject: ssh-mail\r\nprivate SSH mail\r\nEnd mail\r\n'
    )

    def test_mail_response_after_unsolicited_main_prompt(self):
        wire = self.notice + self.mail + MAIL_PROMPT
        for chunks in ([wire], [bytes([x]) for x in wire]):
            with self.subTest(fragmented=len(chunks) > 1):
                channel = ScriptedChannel(chunks)
                result = Screen(channel).cmd('MAIL READ 1', MAIL_PROMPT)
                self.assertIn(self.mail, result)
                self.assertTrue(result.endswith(MAIL_PROMPT))
                self.assertEqual(channel.sent, [b'MAIL READ 1\r'])

    def test_buffered_notice_and_later_output_are_preserved(self):
        following = b'\r\nLater notification\r\n'
        screen = Screen(ScriptedChannel([self.mail + MAIL_PROMPT + following]))
        screen.buf = self.notice
        result = screen.cmd('MAIL READ 1', MAIL_PROMPT)
        self.assertEqual(result, self.notice + self.mail + MAIL_PROMPT)
        self.assertEqual(screen.buf, following)

    def test_main_notice_cannot_complete_missing_mail_response(self):
        screen = Screen(ScriptedChannel([self.notice]))
        with self.assertRaisesRegex(AssertionError, 'missing marker'):
            screen.cmd('MAIL READ 1', MAIL_PROMPT)


class OpenSshCleanupTests(unittest.TestCase):
    def setUp(self):
        self.child = Mock()
        self.child.poll.return_value = None

    def test_no_process_or_early_exit_does_not_signal_any_child(self):
        self.assertEqual(ssh_openssh._reap_ssh_child(None), (None, 'already exited'))
        self.child.poll.return_value = 42
        self.assertEqual(ssh_openssh._reap_ssh_child(self.child), (42, 'already exited'))
        self.child.wait.assert_called_once_with(timeout=5)
        self.child.terminate.assert_not_called()
        self.child.kill.assert_not_called()

    def test_normal_shutdown_and_timeout_keep_distinct_diagnostics(self):
        self.assertEqual(ssh_openssh._reap_ssh_child(self.child), (None, 'test SIGTERM'))
        self.child.terminate.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)
        self.child.kill.assert_not_called()

        self.child.reset_mock()
        self.child.wait.side_effect = [subprocess.TimeoutExpired('ssh', 5), -9]
        self.assertEqual(ssh_openssh._reap_ssh_child(self.child), (None, 'test SIGKILL'))
        self.child.kill.assert_called_once_with()
        self.assertEqual(self.child.wait.call_args_list, [call(timeout=5)] * 2)

    def test_failed_termination_or_interrupted_wait_rechecks_ownership(self):
        for operation in ('terminate', 'wait'):
            for status in (None, 42):
                with self.subTest(operation=operation, status=status):
                    child = Mock()
                    child.poll.side_effect = [None, status]
                    error = OSError(operation)
                    getattr(child, operation).side_effect = [error, -9]
                    with self.assertRaises(OSError) as caught:
                        ssh_openssh._reap_ssh_child(child)
                    self.assertIs(caught.exception, error)
                    self.assertEqual(child.poll.call_count, 2)
                    self.assertEqual(child.kill.call_count, int(status is None))
                    waits = int(operation == 'wait') + int(status is None)
                    self.assertEqual(child.wait.call_args_list, [call(timeout=5)] * waits)

    def test_slave_error_still_reaps_and_attempts_master_close_once(self):
        with patch.object(ssh_openssh, 'os') as os_mock:
            os_mock.close.side_effect = [OSError('slave'), None]
            with self.assertRaisesRegex(OSError, 'slave'):
                ssh_openssh._finish_pty(10, 11, self.child)
            self.assertEqual(os_mock.close.call_args_list, [call(11), call(10)])
            self.child.wait.assert_called_once_with(timeout=5)

    def test_second_timeout_reaches_the_caller_after_master_close(self):
        final = subprocess.TimeoutExpired('kill', 5)
        self.child.wait.side_effect = [subprocess.TimeoutExpired('ssh', 5), final]
        with patch.object(ssh_openssh, 'os') as os_mock:
            with self.assertRaises(subprocess.TimeoutExpired) as caught:
                ssh_openssh._finish_pty(10, None, self.child)
            self.assertIs(caught.exception, final)
            self.child.kill.assert_called_once_with()
            os_mock.close.assert_called_once_with(10)


@unittest.skipUnless(os.name == 'posix', 'real PTY checks require POSIX')
class OpenSshPtyHarnessTests(unittest.TestCase):
    def test_real_terminal_dimensions_prompt_and_separate_stderr(self):
        script = '''import os, termios, time
assert os.isatty(0) and os.isatty(1)
assert termios.tcgetwinsize(0) == (24, 80)
assert os.environ['TERM'] == 'xterm'
os.write(2, b'synthetic SSH diagnostic\\n')
os.write(1, b'MAIN [fixture] > ')
data = b''
while not data.endswith(b'\\r'):
    data += os.read(0, 1)
assert data == b'PING\\r', data
os.write(1, b'PONG\\r\\nMAIN [fixture] > ')
time.sleep(30)
'''
        with contextlib.redirect_stdout(io.StringIO()):
            result = pty_ping([sys.executable, '-c', script])
        self.assertEqual(result['phase'], 'complete')
        self.assertEqual(result['stderr'], b'synthetic SSH diagnostic\n')
        self.assertNotIn(b'synthetic SSH diagnostic', result['terminal_tail'])
        self.assertEqual(result['cleanup'], 'test SIGTERM')
        self.assertIsNotNone(result['returncode'])

    def test_early_exit_reports_error_and_exit_status(self):
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(AssertionError) as error:
            pty_ping(
                [
                    sys.executable,
                    '-c',
                    "import sys; sys.stderr.write('synthetic OpenSSH error'); sys.exit(42)",
                ]
            )
        message = str(error.exception)
        self.assertIn('synthetic OpenSSH error', message)
        self.assertIn("'returncode': 42", message)
        self.assertIn('initial BBS prompt', message)

    def test_timeout_reports_phase_and_reaps_child(self):
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(AssertionError) as error:
            pty_ping([sys.executable, '-c', 'import time; time.sleep(30)'], timeout=0.2)
        message = str(error.exception)
        self.assertIn('TimeoutError', message)
        self.assertIn('test SIGTERM', message)
        self.assertNotIn("'returncode': None", message)


class SshSources(unittest.TestCase):
    def test_fingerprint_bound_to_numeric_member(self):
        name = b'ssh-ed25519'
        blob = len(name).to_bytes(4, 'big') + name + (32).to_bytes(4, 'big') + bytes(32)
        public = 'ssh-ed25519 ' + base64.b64encode(blob).decode()
        self.assertEqual(fingerprint.row(42, public), '42 ' + hashlib.sha256(blob).hexdigest())
        for member, text in [
            (0, public),
            (1000000, public),
            (1, 'from="*" ' + public),
            (1, 'ssh-ed25519 !!!!'),
            (1, 'ssh-rsa ' + public.split()[1]),
        ]:
            with self.assertRaises((ValueError, UnicodeError)):
                fingerprint.row(member, text)

    def test_authentication_uses_worker_not_ui_or_private_member_data(self):
        runtime = (ROOT / 'src/runtime.c').read_text(encoding='utf-8')
        # Delimit the callback itself, independently of the next function's name.
        function = tokens(runtime).split('static int ssh_authenticate (', 1)[1]
        words = function.split('{', 1)[1].split()
        depth = 1
        for index, token in enumerate(words):
            if token == '{':
                depth += 1
            elif token == '}':
                depth -= 1
                if not depth:
                    break
        self.assertEqual(depth, 0)
        body = ' '.join(words[:index])
        mmm = tokens((ROOT / 'src/session_mmm.c').read_text(encoding='utf-8'))
        submit = mmm.split('int mmm_submit (', 1)[1].split('if ( result ==', 1)[0]
        cleanup = 'OPENSSL_cleanse(q, sizeof(*q)); free(q);'
        session = tokens((ROOT / 'src/session.c').read_text(encoding='utf-8'))
        if 'session_submit_owned (' in session:
            accepted = 'session_submit_owned(&c->app, q) == SESSION_OPERATION_ACCEPTED'
            self.assertIn(tokens(accepted), body)
            self.assertIn(tokens('session_submit_owned(s, q);'), submit)
            owned = session.split('session_submit_owned (', 1)[1].split('}', 1)[0]
            self.assertIn(tokens('session_submit(s, q); ' + cleanup + ' return status;'), owned)
        else:
            # The archived quality baseline submits and erases in each caller.
            self.assertIn(
                tokens('session_submit(&c->app, q) == SESSION_OPERATION_ACCEPTED; ' + cleanup),
                body,
            )
            self.assertIn(tokens('session_submit(s, q); ' + cleanup), submit)
        self.assertNotIn('members_auth', body)
        self.assertNotIn('session_line', body)
        transport = tokens((ROOT / 'src/ssh_transport.c').read_text(encoding='utf-8'))
        self.assertIn('SSH_PUBLICKEY_STATE_VALID', transport)
        self.assertIn(tokens('s->authenticated &&'), transport)
        self.assertNotIn('system (', transport)
        self.assertNotIn('execve (', transport)
        self.assertNotIn('members_', transport)

    def test_not_an_os_shell_and_disabled_by_default(self):
        runtime = tokens((ROOT / 'src/runtime.c').read_text(encoding='utf-8'))
        options = ROOT / 'src/runtime_options.c'
        if options.is_file():
            parser = tokens(options.read_text(encoding='utf-8'))
            self.assertIn(tokens('LnSshConfig ssh_config;'), runtime)
            call = 'runtime_parse_options(&options, &ssh_config, argc, argv)'
            self.assertIn(tokens(call), runtime)
            parse = parser.split('int runtime_parse_options (', 1)[1].split('{', 1)[1]
            self.assertTrue(parse.strip().startswith(tokens('initialize_options(options, ssh);')))
            config = parser.split('static void initialize_options (', 1)[1].split(';', 1)[0]
            self.assertIn(tokens('*ssh = (LnSshConfig){'), config)
        else:
            # The archived quality baseline initializes SSH directly in main.
            config = runtime.split('LnSshConfig ssh_config =', 1)[1].split(';', 1)[0]
        self.assertNotIn('. port =', config)
        self.assertIn('SSH_AUTH_METHOD_PASSWORD', (ROOT / 'src/ssh_transport.c').read_text())
        rc = (ROOT / 'ports/comms/liner-notes/files/liner_notes.in').read_text()
        self.assertIn(': ${liner_notes_ssh_port:=0}', rc)
        self.assertIn('--ssh-host-key "$liner_notes_ssh_host_key"', rc)


if __name__ == '__main__':
    unittest.main()
