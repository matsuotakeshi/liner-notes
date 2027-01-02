"""Deterministic serial connector state transitions alongside the real PTY tests."""

import contextlib
import io
import pathlib
import sys
import unittest
from unittest.mock import Mock, call, patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
import serial_connector as sc


class TelnetTest(unittest.TestCase):
    def test_fragmentation_and_duplicate_negotiation(self):
        offers = b'\xff\xfb\x01\xff\xfb\x18\xff\xfd\x03\xff\xfd\x01\xff\xfc\x03\xff\xfe\x01'
        packet = b'a\xff\xff' + offers * 2 + b'\xff\xfa\x18\xff\xff\xf0\xff\xf0b'
        expected = b'\xff\xfd\x01\xff\xfe\x18\xff\xfb\x03\xff\xfc\x01'
        for split in range(len(packet) + 1):
            with self.subTest(split=split):
                codec = sc.Telnet()
                data, reply = codec.feed(packet[:split])
                tail, extra = codec.feed(packet[split:])
                self.assertEqual(data + tail, b'a\xffb')
                self.assertEqual(reply + extra, expected)

    def test_limit_includes_subnegotiation_terminator(self):
        codec = sc.Telnet()
        self.assertEqual(codec.feed(b'\xff\xfa' + bytes(4094) + b'\xff\xf0x'), (b'x', b''))
        codec.feed(b'\xff\xfa' + bytes(4095) + b'\xff')
        with self.assertRaisesRegex(ValueError, 'Oversized Telnet subnegotiation'):
            codec.feed(b'\xf0')


class SessionTest(unittest.TestCase):
    def setUp(self):
        self.events = Mock()
        for name in (
            'device',
            'signal',
            'logging',
            'time',
            'dtr',
            'modem_answer',
            'relay',
            'termios',
            'socket',
        ):
            replacement = patch.object(sc, name, getattr(self.events, name))
            replacement.start()
            self.addCleanup(replacement.stop)
        self.events.termios.TCIOFLUSH = 7
        self.events.device.side_effect = lambda *_: contextlib.nullcontext(3)
        self.events.socket.create_connection.side_effect = lambda *a, **kw: contextlib.closing(
            self.events.stream
        )
        self.events.relay.return_value = 'network closed'
        self.events.time.sleep.side_effect = [None, AssertionError('unexpected reconnect')]

    def invoke(self, *options):
        args = ['serial', '--device', 'line', '--port', '2323', '--timeout', '12', *options]
        with (
            patch.object(sc.sys, 'argv', args),
            patch.object(sc, 'platform_profile', return_value='linux'),
        ):
            sc.main()

    def session_calls(self):
        return [
            entry
            for entry in self.events.mock_calls
            if not entry[0].startswith(('signal.', 'logging.'))
        ]

    def test_loopback_and_range_checks_precede_device_and_signal_setup(self):
        for flag, value, reason in (
            ('--host', '192.0.2.1', 'BBS listener must be loopback'),
            ('--host', '::', 'BBS listener must be loopback'),
            ('--port', '0', 'Invalid port or timeout'),
            ('--port', '65536', 'Invalid port or timeout'),
            ('--timeout', '-1', 'Invalid port or timeout'),
        ):
            with self.subTest(flag=flag, value=value):
                with (
                    contextlib.redirect_stderr(io.StringIO()) as stderr,
                    self.assertRaises(SystemExit) as error,
                ):
                    self.invoke(flag, value, '--once')
                self.assertEqual(error.exception.code, 2)
                self.assertIn(reason, stderr.getvalue())
        self.events.signal.signal.assert_not_called()
        self.events.device.assert_not_called()
        self.events.socket.create_connection.assert_not_called()

    def test_platform_mismatch_stops_before_acquiring_device(self):
        args = ['serial', '--platform', 'freebsd', '--device', 'line', '--once']
        with (
            patch.object(sc.sys, 'argv', args),
            patch.object(sc.sys, 'platform', 'linux'),
            contextlib.redirect_stderr(io.StringIO()) as stderr,
            self.assertRaises(SystemExit) as error,
        ):
            sc.main()
        self.assertEqual(error.exception.code, 2)
        self.assertIn('does not match running OS linux', stderr.getvalue())
        self.events.device.assert_not_called()

    def test_ipv6_and_boundary_options_reach_their_owners(self):
        self.invoke('--host', '::1', '--port', '65535', '--timeout', '0', '--once')
        self.events.socket.create_connection.assert_called_once_with(('::1', 65535), timeout=10)
        self.events.relay.assert_called_once_with(3, self.events.stream, carrier=True, timeout=0)

    def test_modem_once(self):
        self.invoke('--mode', 'modem', '--init', 'ATE0', '--once')
        self.assertEqual(
            self.session_calls(),
            [
                call.device('line', 115200, 'rtscts', 'linux'),
                call.dtr(3, True),
                call.modem_answer(3, 'ATE0'),
                call.socket.create_connection(('127.0.0.1', 2323), timeout=10),
                call.relay(3, self.events.stream, carrier=True, timeout=12),
                call.stream.close(),
                call.dtr(3, False),
                call.termios.tcflush(3, 7),
            ],
        )

    def test_direct_repeat_without_carrier(self):
        self.events.relay.side_effect = ['network closed', KeyboardInterrupt()]
        self.invoke('--ignore-carrier')
        session = [
            call.socket.create_connection(('127.0.0.1', 2323), timeout=10),
            call.relay(3, self.events.stream, carrier=False, timeout=12),
            call.stream.close(),
            call.termios.tcflush(3, 7),
        ]
        self.assertEqual(
            self.session_calls(),
            [
                call.device('line', 115200, 'rtscts', 'linux'),
                *session,
                call.time.sleep(1),
                *session,
            ],
        )

    def check_failure(self, message, *options):
        with (
            contextlib.redirect_stderr(io.StringIO()) as stderr,
            self.assertRaises(SystemExit) as error,
        ):
            self.invoke(*options)
        self.assertEqual(error.exception.code, 1)
        self.assertEqual(stderr.getvalue(), message + '\n')
        self.events.time.sleep.assert_not_called()

    def test_modem_error_stops_before_connect(self):
        self.events.modem_answer.side_effect = OSError('modem error')
        self.check_failure('modem error', '--mode', 'modem')
        self.events.socket.create_connection.assert_not_called()
        self.assertEqual(
            self.session_calls()[-2:], [call.dtr(3, False), call.termios.tcflush(3, 7)]
        )

    def test_connect_error_still_resets_line(self):
        self.events.socket.create_connection.side_effect = OSError('connect error')
        self.check_failure('connect error')
        self.events.relay.assert_not_called()
        self.assertEqual(
            self.session_calls()[-2:], [call.dtr(3, False), call.termios.tcflush(3, 7)]
        )

    def test_relay_error_closes_stream_before_reset(self):
        self.events.relay.side_effect = ValueError('relay error')
        self.check_failure('relay error')
        self.assertEqual(
            self.session_calls()[-3:],
            [
                call.stream.close(),
                call.dtr(3, False),
                call.termios.tcflush(3, 7),
            ],
        )


class DeviceTest(unittest.TestCase):
    def setUp(self):
        self.calls = Mock()
        self.io = self.calls.io
        self.io.O_RDWR = 1
        self.io.O_NOCTTY = 2
        self.io.O_NONBLOCK = 4
        self.io.O_NOFOLLOW = 8
        self.io.open.return_value = 3
        self.io.fstat.return_value.st_mode = sc.stat.S_IFCHR
        self.lock = self.calls.lock
        self.lock.LOCK_EX = 16
        self.lock.LOCK_NB = 32
        self.tty = self.calls.tty
        self.tty.CS8 = 1
        self.tty.CREAD = 2
        self.tty.CLOCAL = 4
        self.tty.CRTSCTS = 8
        self.tty.VMIN = 0
        self.tty.VTIME = 1
        self.tty.TIOCEXCL = 10
        self.tty.TIOCNXCL = 11
        self.tty.TCSANOW = 12
        self.tty.TCIOFLUSH = 13
        self.tty.B9600 = 14
        self.tty.tcgetattr.side_effect = ['saved', [9, 9, 9, 9, 0, 0, [1, 1]]]
        for name, value in (('os', self.io), ('fcntl', self.lock), ('termios', self.tty)):
            replacement = patch.object(sc, name, value)
            replacement.start()
            self.addCleanup(replacement.stop)
        host = patch.object(sc.sys, 'platform', 'linux')
        host.start()
        self.addCleanup(host.stop)

    def test_exclusive_settings_and_restore_order(self):
        with sc.device('/dev/test', 9600, 'rtscts') as fd:
            self.assertEqual(fd, 3)
            self.calls.session()
        self.assertEqual(
            self.calls.mock_calls,
            [
                call.io.open('/dev/test', 15),
                call.io.fstat(3),
                call.lock.flock(3, 48),
                call.lock.ioctl(3, 10),
                call.tty.tcgetattr(3),
                call.tty.tcgetattr(3),
                call.tty.tcsetattr(3, 12, [0, 0, 15, 0, 14, 14, [0, 0]]),
                call.tty.tcflush(3, 13),
                call.session(),
                call.tty.tcsetattr(3, 12, 'saved'),
                call.lock.ioctl(3, 11),
                call.io.close(3),
            ],
        )

    def test_exclusivity_refused_does_not_unlock_another_session(self):
        self.lock.ioctl.side_effect = OSError('busy')
        with self.assertRaisesRegex(OSError, 'busy'), sc.device('/dev/test', 9600, 'none'):
            self.fail('device should be busy')
        self.lock.ioctl.assert_called_once_with(3, 10)
        self.tty.tcgetattr.assert_not_called()
        self.io.close.assert_called_once_with(3)

    def test_read_failure_releases_lock_without_restoring_unknown_settings(self):
        self.tty.tcgetattr.side_effect = OSError('read settings')
        with self.assertRaisesRegex(OSError, 'read settings'), sc.device('/dev/test', 9600, 'none'):
            self.fail('device should be unavailable')
        self.tty.tcsetattr.assert_not_called()
        self.assertEqual(self.calls.mock_calls[-2:], [call.lock.ioctl(3, 11), call.io.close(3)])

    def test_failed_restore_still_unlocks_and_closes(self):
        self.tty.tcsetattr.side_effect = [None, OSError('restore')]
        with self.assertRaisesRegex(OSError, 'restore'), sc.device('/dev/test', 9600, 'none'):
            raise KeyboardInterrupt
        self.assertEqual(self.calls.mock_calls[-2:], [call.lock.ioctl(3, 11), call.io.close(3)])


class ModemTest(unittest.TestCase):
    def answer(self, responses, times=None):
        self.incoming = iter(responses)

        def read(fd, count):
            self.assertEqual((fd, count), (3, 1))
            return bytes([next(self.incoming)])

        with (
            patch.object(sc, 'write_all') as write,
            patch.object(sc.select, 'select', return_value=([3], [], [])),
            patch.object(sc.os, 'read', side_effect=read),
            patch.object(sc.time, 'monotonic', return_value=0, side_effect=times),
        ):
            sc.modem_answer(3, 'ATE0', timeout=4)
            return write.call_args_list

    def test_retry_on_busy_and_preserve_first_terminal_byte(self):
        writes = self.answer(b'RING\rOK\r\nCONNECT\rRING\rBUSY\rRING\rCONNECT 9600\rZ')
        self.assertEqual(writes, [call(3, b'ATE0\r'), call(3, b'ATA\r'), call(3, b'ATA\r')])
        self.assertEqual(bytes(self.incoming), b'Z')

    def test_reject_and_limit(self):
        with self.assertRaisesRegex(ConnectionError, 'initialization rejected'):
            self.answer(b'ERROR\r')
        with self.assertRaisesRegex(ValueError, 'Oversized modem response'):
            self.answer(b'X' * 513)

    def test_deadline_restarts_after_ring(self):
        # The wait for RING does not consume the answer deadline.
        self.answer(b'OK\rRING\rCONNECT\r', [0] * 4 + [80] + [83] * 8)
        with self.assertRaisesRegex(TimeoutError, 'Modem response timeout'):
            self.answer(b'OK\rRING\r', [0] * 4 + [80, 84])


class RelayTest(unittest.TestCase):
    def setUp(self):
        self.peer = Mock()

    def test_network_eof_drains_short_serial_writes(self):
        self.peer.recv.side_effect = [BlockingIOError(), b'abc', b'']
        ready = [
            ([self.peer], [], []),
            ([self.peer], [], []),
            ([self.peer], [3], []),
            ([], [3], []),
            ([], [3], []),
        ]
        chunks = []

        def write(fd, data):
            chunks.append(bytes(data))
            if len(chunks) == 1:
                raise BlockingIOError
            return min(2, len(data))

        with (
            patch.object(sc.select, 'select', side_effect=ready) as wait,
            patch.object(sc.os, 'write', write),
        ):
            self.assertEqual(sc.relay(3, self.peer), 'BBS closed')
        self.assertEqual(chunks, [b'abc', b'abc', b'c'])
        self.assertEqual(wait.call_args_list[-1], call([], [3], [], 0.25))

    def test_eof_invalidates_pending_network_write_without_losing_terminal_tail(self):
        # A single poll may report both EOF and writability. Both queues
        # were nonempty before the poll, but only the serial tail survives.
        for final in (b'', b'last'):
            with self.subTest(final=final):
                self.peer.reset_mock()
                self.peer.recv.side_effect = [final or BlockingIOError(), b'']
                self.peer.send.return_value = 0
                ready = [
                    ([3, self.peer], [], []),
                    ([self.peer], [3, self.peer] if final else [self.peer], []),
                    ([], [3], []),
                ]
                chunks = []

                def write(fd, data):
                    chunks.append(bytes(data))
                    return min(2, len(data))

                with (
                    patch.object(sc.select, 'select', side_effect=ready),
                    patch.object(sc.os, 'read', return_value=b'query'),
                    patch.object(sc.os, 'write', write),
                ):
                    result = sc.relay(3, self.peer)
                self.assertEqual(chunks, [b'last', b'st'] if final else [])
                self.assertEqual(result, 'BBS closed')
                self.peer.send.assert_not_called()

    def test_escape_iac_and_stop_on_zero_write(self):
        sent = []

        def send(data):
            sent.append(bytes(data))
            return 1 if len(sent) == 1 else 0

        self.peer.send.side_effect = send
        ready = [([3], [], []), ([], [self.peer], []), ([], [self.peer], [])]
        with (
            patch.object(sc.select, 'select', side_effect=ready),
            patch.object(sc.os, 'read', return_value=b'x\xff'),
        ):
            self.assertEqual(sc.relay(3, self.peer), 'write closed')
        self.assertEqual(sent, [b'x\xff\xff', b'\xff\xff'])

    def test_read_interest_reserves_space_for_telnet_expansion(self):
        # Shrink the queues so one read can reach the existing safety margin.
        ready = [
            ([3], [], []),
            ([], [self.peer], []),
            ([self.peer], [], []),
            ([], [3], []),
            ([3], [], []),
        ]
        with (
            patch.object(sc, 'LIMIT', 8192 + 4096),
            patch.object(sc.select, 'select', side_effect=ready) as wait,
            patch.object(sc.os, 'read', side_effect=[b'\xff' * 2048, b'']),
            patch.object(sc.os, 'write', return_value=4096),
        ):
            self.peer.send.return_value = 4096
            self.peer.recv.return_value = b'x' * 4096
            self.assertEqual(sc.relay(3, self.peer), 'serial closed')
        both = call([3, self.peer], [], [], 0.25)
        self.assertEqual(
            wait.call_args_list,
            [both, call([], [self.peer], [], 0.25), both, call([3], [3], [], 0.25), both],
        )

    def test_disconnect_precedence(self):
        with (
            patch.object(sc, 'carrier_present', return_value=False),
            patch.object(sc.select, 'select') as wait,
        ):
            self.assertEqual(sc.relay(3, self.peer, carrier=True), 'carrier lost')
            with patch.object(sc.time, 'monotonic', side_effect=[0, 6]):
                self.assertEqual(sc.relay(3, self.peer, timeout=5), 'inactivity timeout')
            wait.assert_not_called()
            wait.return_value = ([3, self.peer], [], [])
            with patch.object(sc.os, 'read', return_value=b''):
                self.assertEqual(sc.relay(3, self.peer), 'serial closed')
            self.peer.recv.assert_not_called()


if __name__ == '__main__':
    unittest.main()
