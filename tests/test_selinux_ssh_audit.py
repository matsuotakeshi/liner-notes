"""Strict SSH audit acceptance for the Hosted SELinux fixture (no MAC claim)."""

from contextlib import contextmanager
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
import selinux_ssh
from selinux_ssh import check_bootstrap_ssh_audit, check_terminal_session


class SSHAuditTests(unittest.TestCase):
    def audit(self, slots=(0, 0, 0, 0)):
        return ''.join(
            f'SSH auth {status} slot={slot}\n'
            for status, slot in zip(('rejected', 'accepted', 'accepted', 'accepted'), slots)
        )

    def test_exact_events_allow_slot_reuse_or_delayed_cleanup(self):
        for slots in ((0, 0, 0, 0), (0, 1, 2, 3), (4, 0, 8, 0)):
            check_bootstrap_ssh_audit(self.audit(slots))

    def test_missing_and_extra_events_rejected(self):
        good = self.audit()
        for output in (
            '',
            '\n'.join(good.splitlines()[:-1]),
            good + 'SSH auth accepted slot=0\n',
            good + '\n',
        ):
            with self.subTest(output=output), self.assertRaises(AssertionError):
                check_bootstrap_ssh_audit(output)

    def test_wrong_status_or_order_rejected(self):
        good = self.audit()
        for output in (
            good.replace('rejected', 'accepted'),
            good.replace('accepted', 'rejected', 1),
            '\n'.join(reversed(good.splitlines())),
        ):
            with self.assertRaises(AssertionError):
                check_bootstrap_ssh_audit(output)

    def test_malformed_events_and_secret_output_rejected_without_echo(self):
        good = self.audit()
        for replacement in (
            'slot=-1',
            'slot=00',
            'slot=x',
            'slot=0 extra',
            'slot=0 password=SYNTHETIC_SECRET',
            'slot=0\rsecret',
            'slot=0\x00',
            'slot=١',
        ):
            with (
                self.subTest(replacement=replacement),
                self.assertRaises(AssertionError) as failure,
            ):
                check_bootstrap_ssh_audit(good.replace('slot=0', replacement, 1))
            self.assertNotIn('SYNTHETIC_SECRET', str(failure.exception))
        with self.assertRaises(AssertionError):
            check_bootstrap_ssh_audit(
                good.replace('SSH auth rejected', 'unexpected runtime error', 1)
            )


class SSHRefusal(Exception):
    pass


class TerminalSessionTests(unittest.TestCase):
    def setUp(self):
        self.transport = Mock()
        self.screen = Mock()
        self.screen.cmd.side_effect = [
            b'PONG',
            '日本語'.encode(),
            b'Persisted under Enforcing',
            b'Private mail under Enforcing',
            b'',
        ]

    def exercise(self):
        check_terminal_session(self.transport, self.screen, b'MAIL', SSHRefusal)

    def test_refusal_before_open_has_no_channel_to_close(self):
        self.transport.open_session.side_effect = SSHRefusal()
        self.exercise()
        self.transport.open_session.return_value.close.assert_not_called()

    def test_refusal_after_open_closes_extra_channel(self):
        channel = self.transport.open_session.return_value
        channel.exec_command.side_effect = EOFError()
        self.exercise()
        channel.close.assert_called_once_with()
        self.transport.close.assert_not_called()

    def test_unexpected_command_success_fails_and_closes_channel(self):
        channel = self.transport.open_session.return_value
        with self.assertRaisesRegex(AssertionError, 'Extra SSH channel'):
            self.exercise()
        channel.close.assert_called_once_with()


class AuthenticationRefusal(SSHRefusal):
    pass


class FirstChannelTests(unittest.TestCase):
    """The first session must open before a rejected exec can count as a pass."""

    def setUp(self):
        self.connections = [Mock() for _ in range(4)]
        for transport in self.connections:
            transport.get_remote_server_key.return_value.get_base64.return_value = 'host'
        self.connections[0].auth_password.side_effect = AuthenticationRefusal()
        self.first = self.connections[-1].open_session

    @contextmanager
    def probe_environment(self, count):
        client = Mock(AuthenticationException=AuthenticationRefusal, SSHException=SSHRefusal)
        screen = Mock()
        screen.loopback_transport.side_effect = self.connections
        with (
            patch.dict(sys.modules, {'paramiko': client, 'ssh_screen': screen}),
            patch.object(selinux_ssh.Path, 'read_text', return_value='type host'),
            patch.object(selinux_ssh, 'check_terminal_session'),
            patch.object(selinux_ssh.time, 'sleep'),
            patch.object(selinux_ssh, 'print', create=True) as report,
        ):
            try:
                yield report
            finally:
                self.assertEqual(screen.loopback_transport.call_count, count)
                for transport in self.connections[:count]:
                    transport.close.assert_called_once_with()
                for unused in self.connections[count:]:
                    self.assertEqual(unused.mock_calls, [])

    def exercise(self):
        with self.probe_environment(4) as report:
            try:
                selinux_ssh.probe(1234, 'fixture', 'client')
            except Exception:
                report.assert_not_called()
                raise
        report.assert_called_once()

    def check_setup_failure(self, count, error):
        with self.probe_environment(count) as report:
            with self.assertRaises(error):
                selinux_ssh.probe(1234, 'fixture', 'client')
            report.assert_not_called()

    def test_host_mismatch_stops_before_submitting_credentials(self):
        first = self.connections[0]
        first.get_remote_server_key.return_value.get_base64.return_value = 'different'
        self.check_setup_failure(1, AssertionError)
        first.auth_password.assert_not_called()
        first.auth_publickey.assert_not_called()
        first.open_session.assert_not_called()

    def test_incomplete_password_authentication_cannot_open_a_terminal(self):
        login = self.connections[1]
        login.is_authenticated.return_value = False
        self.check_setup_failure(2, AssertionError)
        login.auth_password.assert_called_once()
        login.auth_publickey.assert_not_called()
        login.open_session.assert_not_called()

    def test_pty_interrupt_closes_the_key_session_before_shell_start(self):
        login = self.connections[2]
        channel = login.open_session.return_value
        channel.get_pty.side_effect = KeyboardInterrupt()
        self.check_setup_failure(3, KeyboardInterrupt)
        login.auth_publickey.assert_called_once()
        login.auth_password.assert_not_called()
        channel.get_pty.assert_called_once_with(term='xterm', width=80, height=24)
        channel.invoke_shell.assert_not_called()

    def test_open_failure_is_not_an_exec_refusal(self):
        self.first.side_effect = SSHRefusal()
        with self.assertRaises(SSHRefusal):
            self.exercise()
        self.first.return_value.exec_command.assert_not_called()

    def test_refused_exec_on_open_first_channel(self):
        self.first.return_value.exec_command.side_effect = SSHRefusal()
        self.exercise()
        self.first.assert_called_once_with(timeout=10)
        self.first.return_value.exec_command.assert_called_once_with('id')

    def test_unexpected_first_command_success_fails(self):
        with self.assertRaisesRegex(AssertionError, 'First-channel SSH exec'):
            self.exercise()


class DoorDisconnectTests(unittest.TestCase):
    def setUp(self):
        self.events = Mock()
        self.connect = Mock()
        sessions = []
        for pid in (11, 22, 33):
            session = Mock()
            self.events.attach_mock(session, f'session{pid}')
            session.screen.cmd.side_effect = [f'CONFINED {pid} DENIED'.encode(), b'Back to BBS']
            sessions.append((session.transport, session.screen))
        self.connect.side_effect = sessions

    def exercise(self):
        with (
            patch.dict(sys.modules, {'test_door_resize': self.events}),
            patch.object(selinux_ssh.time, 'sleep', self.events.pause),
        ):
            selinux_ssh.check_door_disconnects(self.connect)

    def test_close_before_waiting_for_each_door(self):
        self.exercise()
        self.assertEqual(
            self.events.mock_calls,
            [
                call.session11.screen.cmd('DOOR 1', b'KEY> '),
                call.session11.screen.cmd('q'),
                call.session11.transport.close(),
                call.gone(11),
                call.pause(1.1),
                call.session22.screen.cmd('DOOR 1', b'KEY> '),
                call.session22.screen.cmd('x'),
                call.session22.transport.close(),
                call.gone(22),
                call.pause(1.1),
                call.session33.screen.cmd('DOOR 1', b'KEY> '),
                call.session33.transport.close(),
                call.gone(33),
                call.pause(1.1),
            ],
        )

    def test_missing_denial_closes_without_guessing_a_process(self):
        self.events.session11.screen.cmd.side_effect = [b'CONFINED 11']
        with self.assertRaisesRegex(AssertionError, 'MAC rejection'):
            self.exercise()
        self.events.session11.transport.close.assert_called_once_with()
        self.events.gone.assert_not_called()
        self.connect.assert_called_once()


if __name__ == '__main__':
    unittest.main()
