"""Strict SSH audit acceptance for the Hosted SELinux fixture (no MAC claim)."""

from pathlib import Path
import sys
import unittest
from unittest.mock import Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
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
            'slot=ﾙ｡',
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


if __name__ == '__main__':
    unittest.main()
