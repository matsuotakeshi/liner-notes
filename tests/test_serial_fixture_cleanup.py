"""Failure paths of the serial PTY acceptance test without a real line."""

from contextlib import ExitStack
import subprocess
import unittest
from unittest.mock import Mock, call, patch

import test_serial_connector as fixture


class SerialFixtureTest(unittest.TestCase):
    def setUp(self):
        patches = ExitStack()
        self.addCleanup(patches.close)
        self.events = Mock()
        for name in ('Server', 'pty', 'os', 'termios', 'launch_connector', 'check_login_and_quit'):
            patches.enter_context(patch.object(fixture, name, getattr(self.events, name)))
        self.events.pty.openpty.return_value = (11, 12)
        self.server = self.events.Server.return_value
        self.process = self.events.launch_connector.return_value

    def test_terminal_setup_failure_releases_both_descriptors(self):
        self.events.termios.tcgetattr.side_effect = OSError('settings')
        with self.assertRaisesRegex(OSError, 'settings'):
            fixture.check_serial_line()
        self.assertEqual(self.events.os.close.call_args_list, [call(11), call(12)])

    def test_open_failure_stops_the_station(self):
        self.events.pty.openpty.side_effect = OSError('openpty')
        with self.assertRaisesRegex(OSError, 'openpty'):
            fixture.check_bbs_session('runtime')
        self.server.close.assert_called_once_with()
        self.events.os.close.assert_not_called()

    def test_launch_failure_closes_the_line_before_the_station(self):
        self.events.launch_connector.side_effect = OSError('launch')
        with self.assertRaisesRegex(OSError, 'launch'):
            fixture.check_bbs_session('runtime')
        self.assertEqual(
            self.events.mock_calls[-3:],
            [call.os.close(11), call.os.close(12), call.Server().close()],
        )

    def test_timeout_reaps_the_child_and_propagates(self):
        timeout = subprocess.TimeoutExpired('connector', 5)
        self.events.check_login_and_quit.side_effect = ConnectionError('login')
        self.process.poll.return_value = None
        self.process.wait.side_effect = [timeout, -9]
        with self.assertRaises(subprocess.TimeoutExpired) as raised:
            fixture.check_bbs_session('runtime')
        self.assertIs(raised.exception, timeout)
        self.process.terminate.assert_called_once_with()
        self.process.kill.assert_called_once_with()
        self.assertEqual(self.process.wait.call_args_list, [call(timeout=5)] * 2)
        self.assert_released()

    def test_completed_process_needs_no_signals(self):
        self.process.poll.return_value = 0
        fixture.check_bbs_session('runtime')
        self.process.terminate.assert_not_called()
        self.process.kill.assert_not_called()
        self.assert_released()

    def assert_released(self):
        self.process.stdout.close.assert_called_once_with()
        self.process.stderr.close.assert_called_once_with()
        self.assertEqual(self.events.os.close.call_args_list, [call(11), call(12)])
        self.server.close.assert_called_once_with()


class RelayFixtureTest(unittest.TestCase):
    def setUp(self):
        patches = ExitStack()
        self.addCleanup(patches.close)
        self.network = patches.enter_context(patch.object(fixture, 'socket'))
        self.listener = self.network.socket.return_value
        self.client = self.network.create_connection.return_value
        self.peer = Mock()
        self.listener.accept.return_value = (self.peer, 'local')
        patches.enter_context(patch.object(fixture, 'receive', side_effect=lambda fd, data: data))
        patches.enter_context(patch.object(fixture, 'os'))
        self.pool = Mock()
        self.pool.submit.return_value.result.return_value = 'BBS closed'

    def test_accept_failure_releases_listener_and_client(self):
        self.listener.accept.side_effect = OSError('accept')
        with self.assertRaisesRegex(OSError, 'accept'):
            fixture.check_telnet_relay(11, 12, self.pool)
        self.listener.close.assert_called_once_with()
        self.client.close.assert_called_once_with()

    def test_fragmented_negotiation_and_body(self):
        body = (bytes(range(256)) * 32).replace(b'\xff', b'\xff\xff')
        self.peer.recv.side_effect = [
            b'\xff',
            b'\xfd\x01',
            b'\xff\xfd',
            b'\x00',
            body[:256],
            body[256:],
        ]
        fixture.check_telnet_relay(11, 12, self.pool)
        self.client.close.assert_called_once_with()
        self.peer.close.assert_called_once_with()

    def test_eof_in_payload_does_not_spin(self):
        self.peer.recv.side_effect = [
            b'\xff\xfd\x01',
            b'\xff\xfd\x00',
            b'',
            RuntimeError('re-read EOF'),
        ]
        with self.assertRaisesRegex(AssertionError, 'EOF'):
            fixture.check_telnet_relay(11, 12, self.pool)
        self.assertEqual(self.peer.recv.call_count, 3)
        self.client.close.assert_called_once_with()
        self.peer.close.assert_called_once_with()


if __name__ == '__main__':
    unittest.main()
