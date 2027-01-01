"""Outbound legacy transfers without a TTY, external peers or account storage."""

import binascii
import contextlib
import datetime
import io
import pathlib
import sys
import tempfile
import unittest
from unittest.mock import Mock, call, patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
import legacy_transfer as legacy
import test_stage61_protocols as protocols
import test_stage69_transfer as xmodem


class IndependentWireTests(unittest.TestCase):
    """Synthetic frames exercise the independent receivers, without starting lrzsz."""

    @staticmethod
    def frame(data, number=1, *, checksum=False):
        kind = 1 if len(data) == 128 else 2
        trailer = (
            bytes([sum(data) % 256]) if checksum else binascii.crc_hqx(data, 0).to_bytes(2, 'big')
        )
        return bytes([kind, number, 255 - number]) + data + trailer

    def wire(self, module, frames):
        pending = io.BytesIO(frames)
        self.sock = Mock()
        self.sock.recv.side_effect = lambda size: pending.read(min(size, 5))
        return patch.object(module, 'fixture', side_effect=lambda action, peer: peer(self.sock))

    def check_x(self, variant, frames, payload):
        with self.wire(xmodem, frames), patch.object(xmodem, 'ZmodemProcess'):
            xmodem._check_wire_blocks('rz', 'sz', variant, self.path, payload)

    def check_g(self, frames, payload):
        with self.wire(protocols, frames), patch.object(protocols, 'peer', return_value=self.path):
            protocols.check_ymodem_g(self.root, '.', self.path.name, self.path, payload, 'sz')

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = pathlib.Path(temp.name)
        self.path = self.root / 'file'
        self.data = bytes(range(128))
        self.path.write_bytes(self.data)

    def test_x_variants_acknowledge_verified_frames_and_end(self):
        for mode in ('s', 'x', 'k'):
            with self.subTest(mode=mode):
                first = self.data * (8 if mode == 'k' else 1)
                frames = self.frame(first, checksum=mode == 's')
                frames += self.frame(self.data, 2, checksum=mode == 's')
                self.check_x(mode, frames + b'\x04', first + self.data)
                start = b'\x15' if mode == 's' else b'C'
                self.assertEqual(
                    self.sock.sendall.call_args_list, [call(start)] + [call(b'\x06')] * 3
                )

    def test_x_rejects_wrong_size_sequence_inverse_trailer_and_short_reads_before_ack(self):
        for mode in ('s', 'x', 'k'):
            data = self.data * (8 if mode == 'k' else 1)
            packet = self.frame(data, checksum=mode == 's')
            for index in (0, 1, 2, -1, None):
                with self.subTest(mode=mode, index=index):
                    damaged = bytearray(packet)
                    if index is None:
                        damaged.pop()
                    elif index == 0:
                        wrong_size = self.data if mode == 'k' else self.data * 8
                        damaged = self.frame(wrong_size, checksum=mode == 's') + b'\x04'
                    else:
                        damaged[index] ^= 3
                    with self.assertRaises(AssertionError):
                        self.check_x(mode, damaged, data)
                    self.sock.sendall.assert_called_once_with(b'\x15' if mode == 's' else b'C')

    def test_g_header_stream_and_empty_batch_terminator(self):
        start = self.frame(b'file\0'.ljust(128, b'\0'), 0)
        end = self.frame(bytes(128), 0)
        self.check_g(start + self.frame(self.data) + b'\x04' + end, self.data)
        self.assertEqual(self.sock.sendall.call_args_list, [call(b'G'), call(b'G'), call(b'\x06G')])

    def test_g_rejects_invalid_header_crc_before_data_request(self):
        start = bytearray(self.frame(b'file\0'.ljust(128, b'\0'), 0))
        start[-1] ^= 1
        with self.assertRaises(AssertionError):
            self.check_g(start, self.data)
        self.sock.sendall.assert_called_once_with(b'G')


class LegacySendTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = pathlib.Path(directory.name) / 'first.txt'
        self.path.write_bytes(b'abc')
        self.empty = self.path.with_name('empty.txt')
        self.empty.touch()
        self.events = Mock()

    @contextlib.contextmanager
    def terminal(self, fd):
        self.events.enter(fd)
        try:
            yield
        finally:
            self.events.leave(fd)

    def send(self, protocol, *paths):
        with (
            patch.object(legacy, 'Wire', return_value=self.events) as wire,
            patch.object(legacy, 'raw_terminal', self.terminal),
        ):
            legacy.LegacyEngine(protocol, timeout=8).send_many(
                paths, 3, 4, self.events.authorize, self.events.completed
            )
            wire.assert_called_once_with(3, 4, 8, self.events.authorize)

    def check_frame(self, frame, sequence, payload):
        marker = 1 if len(payload) == 128 else 2
        self.assertEqual(frame[:3], bytes((marker, sequence, 255 - sequence)))
        self.assertEqual(frame[3:-2], payload)
        self.assertEqual(binascii.crc_hqx(frame[3:], 0), 0)

    def test_ymodem_g_framing_and_ack(self):
        self.send('g', self.path)
        header, data, end, final = [item.args[0] for item in self.events.write.call_args_list]
        self.check_frame(header, 0, (b'first.txt\0' + b'3\0').ljust(128, b'\0'))
        self.check_frame(data, 1, b'abc'.ljust(1024, b'\x1a'))
        self.assertEqual(end, b'\x04')
        self.check_frame(final, 0, bytes(128))
        self.assertEqual(
            self.events.mock_calls,
            [
                call.enter(3),
                call.expect(b'G'),
                call.write(header),
                call.expect(b'G'),
                call.write(data),
                call.write(end),
                call.expect(b'\x06'),
                call.completed(self.path),
                call.expect(b'G'),
                call.write(final),
                call.leave(3),
                call.authorize(),
            ],
        )

    def test_ymodem_g_sequence_wrap_and_restart(self):
        self.path.write_bytes(b'x' * (256 * 1024))
        self.send('g', self.path, self.path)
        frames = [c.args[0] for c in self.events.write.call_args_list if c.args[0][:1] == b'\x02']
        self.assertEqual([frame[1] for frame in frames], (list(range(1, 256)) + [0]) * 2)

    def test_mlink_batch(self):
        with patch.object(legacy, 'datetime', wraps=datetime) as clock:
            clock.timezone = datetime.timezone
            clock.datetime.now.return_value = datetime.datetime(2027, 1, 2, 3, 4)
            self.send('m', self.path, self.empty)
            clock.datetime.now.assert_called_with(datetime.timezone.utc)
        self.assertEqual(
            self.events.mock_calls,
            [
                call.enter(3),
                call.expect(b'M'),
                call.write(b'first.txt 3 202701020304\r'),
                call.expect(b'M'),
                call.write(b'abc'),
                call.expect(b'E'),
                call.completed(self.path),
                call.expect(b'M'),
                call.write(b'empty.txt 0 202701020304\r'),
                call.expect(b'M'),
                call.expect(b'E'),
                call.completed(self.empty),
                call.write(b'\r'),
                call.read_mlink_trailer(),
                call.leave(3),
                call.authorize(),
            ],
        )

    def test_mlink_optional_trailer_consumed_before_terminal_release(self):
        # Some receivers send E for the closing CR. A batch receiver can first
        # request another header with M. Old single-file peers may stop at CR.
        for trailer in (b'', b'E', b'ME', b'M'):
            with self.subTest(trailer=trailer):
                incoming = bytearray(b'MME' + trailer)
                writes = []

                def ready(readers, writers, errors, timeout):
                    if readers and len(writes) == 3:
                        self.assertGreater(timeout, 0)
                        self.assertLessEqual(timeout, 1)
                    return (readers if incoming else [], writers, [])

                def read(fd, size):
                    self.assertEqual(size, 1)
                    return bytes([incoming.pop(0)])

                def write(fd, block):
                    writes.append(bytes(block))
                    return len(block)

                with (
                    patch.object(legacy, 'raw_terminal', self.terminal),
                    patch.object(legacy, 'select') as poll,
                    patch.object(legacy, 'os') as io,
                ):
                    poll.select.side_effect = ready
                    io.read.side_effect = read
                    io.write.side_effect = write
                    legacy.LegacyEngine('m').send(self.path, 3, 4, lambda: None)
                self.assertEqual(writes[1:], [b'abc', b'\r'])
                self.assertEqual(incoming, b'')

    def test_mlink_rejects_invalid_or_repeated_trailer(self):
        for responses in ([b'?'], [b'M', b'M']):
            wire = legacy.Wire(3, 4, 8, lambda: None)
            with (
                self.subTest(responses=responses),
                patch.object(legacy.select, 'select', return_value=([3], [], [])),
                patch.object(legacy.os, 'read', side_effect=responses),
                self.assertRaisesRegex(legacy.TransferFailure, 'Unexpected protocol response'),
            ):
                wire.read_mlink_trailer()

    def test_missing_second_ack_preserves_first_completion_only(self):
        for protocol in ('m', 'g'):
            with self.subTest(protocol=protocol):
                self.events.reset_mock()
                self.events.expect.side_effect = [None] * 5 + [
                    legacy.TransferFailure('missing ack')
                ]
                with self.assertRaisesRegex(legacy.TransferFailure, 'missing ack'):
                    self.send(protocol, self.path, self.empty)
                self.events.completed.assert_called_once_with(self.path)
                self.assertEqual(self.events.mock_calls[-1], call.leave(3))
                self.events.authorize.assert_not_called()

    def test_text_terminator_and_final_authorization(self):
        self.path.write_bytes(b'abc\t\r\n')
        self.events.authorize.side_effect = PermissionError
        with self.assertRaises(PermissionError):
            self.send('t', self.path)
        self.assertEqual(
            self.events.mock_calls,
            [
                call.enter(3),
                call.write(b'abc\t\r\n'),
                call.write(b'\x1a'),
                call.leave(3),
                call.authorize(),
            ],
        )

    def test_text_preflight_rejects_late_control_before_any_output(self):
        self.path.write_bytes(b'a' * 65536 + b'\x1a')
        with self.assertRaisesRegex(legacy.TransferFailure, 'Not a text file'):
            self.send('t', self.path)
        self.assertEqual(self.events.mock_calls, [call.enter(3), call.leave(3)])

    def test_batch_limit_before_terminal_setup(self):
        with patch.object(legacy, 'MAX_BATCH_BYTES', 4):
            with self.assertRaisesRegex(legacy.TransferFailure, 'Batch limit'):
                self.send('g', self.path, self.path)
        self.assertEqual(self.events.mock_calls, [])


if __name__ == '__main__':
    unittest.main()
