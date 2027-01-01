"""Exercise inbound legacy transfers against short frame sequences and real files."""

import binascii
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
import legacy_transfer as legacy


def frame(sequence, data, size=128):
    block = data.ljust(size, b'\0')
    prefix = bytes((1 if size == 128 else 2, sequence, 255 - sequence))
    return prefix + block + binascii.crc_hqx(block, 0).to_bytes(2, 'big')


class LegacyReceiveTest(unittest.TestCase):
    def receive(self, protocol, content, *, batch=False, sync_error=None, **options):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = pathlib.Path(scratch.name)
        self.events = []
        incoming = io.BytesIO(content)

        def read(wire, size):
            data = incoming.read(size)
            if len(data) != size:
                raise legacy.TransferFailure('Peer disconnected')
            return data

        @contextlib.contextmanager
        def terminal(fd):
            try:
                yield
            finally:
                self.events.append('restored')

        def sync(fd):
            self.events.append('sync')
            if sync_error:
                raise sync_error

        engine = legacy.LegacyEngine(protocol, **options)
        operation = engine.receive_many if batch else engine.receive
        with (
            patch.object(legacy.Wire, 'read', read),
            patch.object(legacy.Wire, 'write', lambda wire, data: self.events.append(data)),
            patch.object(legacy, 'raw_terminal', terminal),
            patch.object(legacy.os, 'fsync', sync),
        ):
            return operation(self.root, 3, 4, lambda: self.events.append('authorized'))

    def test_yg_wrap_padding_and_empty_second_file(self):
        content = frame(0, b'b\0' + b'32769 1234')
        content += b''.join(frame(i & 255, bytes([i & 255]) * 128) for i in range(1, 257))
        content += frame(1, b'last', 1024) + b'\x04'
        content += frame(0, b'a\0' + b'0') + b'\x04' + frame(0, b'')
        a, b = self.receive('g', content, batch=True)
        self.assertEqual(a.read_bytes(), b'')
        self.assertEqual(
            b.read_bytes(), b''.join(bytes([i & 255]) * 128 for i in range(1, 257)) + b'l'
        )
        self.assertEqual(
            self.events,
            [b'G', b'G', 'sync', b'\x06'] * 2 + [b'G', 'restored', 'authorized'],
        )

    def test_yg_rejects_incomplete_or_invalid_records_before_ack(self):
        header = frame(0, b'x\0' + b'1')
        bad_crc = bytearray(frame(1, b'data'))
        bad_crc[-1] ^= 1
        for content, error in (
            (b'\x04', 'Missing YMODEM-g header'),
            (frame(1, b'x'), 'Missing YMODEM-g header'),
            (frame(0, b'x\0bad'), 'Missing file size'),
            (header + b'\x04', 'Premature YMODEM-g EOF'),
            (header + bad_crc, 'CRC error'),
            (header + frame(2, b'x'), 'sequence mismatch'),
            (header + frame(1, b'x') + frame(2, b'y'), 'sequence mismatch'),
        ):
            with self.subTest(error=error):
                with self.assertRaisesRegex(legacy.TransferFailure, error):
                    self.receive('g', content)
                self.assertNotIn(b'\x06', self.events)
                self.assertNotIn('sync', self.events)
                self.assertEqual(self.events[-1], 'restored')

    def test_mlink_single_and_batch_termination(self):
        for batch in (False, True):
            with self.subTest(batch=batch):
                self.receive('m', b'item 3 0\rabc\r', batch=batch)
                self.assertEqual((self.root / 'item').read_bytes(), b'abc')
                self.assertEqual(
                    self.events,
                    [b'M', b'M', 'sync', b'E']
                    + ([b'M'] if batch else [])
                    + [b'E', 'restored', 'authorized'],
                )

    def test_mlink_rejects_bad_headers_and_missing_trailer(self):
        for content, error in (
            (b'\r', 'Empty M-LINK transfer'),
            (b'item -1 0\r', 'Invalid M-LINK header'),
            (b'item 3 0\rabc?', 'Unexpected protocol response'),
        ):
            with self.subTest(content=content):
                with self.assertRaisesRegex(legacy.TransferFailure, error):
                    self.receive('m', content)
                self.assertEqual(self.events[-1], 'restored')

    def test_limits_checked_before_opening_next_file(self):
        for protocol, first, second in (
            ('g', frame(0, b'a\0' + b'1') + frame(1, b'q') + b'\x04', frame(0, b'b\0' + b'2')),
            ('m', b'a 1 0\rq', b'b 2 0\r'),
        ):
            for limit, maximum in (
                ('MAX_BATCH_BYTES', 2),
                ('MAX_BATCH_FILES', 1),
                ('MAX_BYTES', 1),
            ):
                with (
                    self.subTest(protocol=protocol, limit=limit),
                    patch.object(legacy, limit, maximum),
                ):
                    with self.assertRaisesRegex(legacy.TransferFailure, 'batch limit'):
                        self.receive(protocol, first + second, batch=True)
                    self.assertEqual((self.root / 'a').read_bytes(), b'q')
                    self.assertFalse((self.root / 'b').exists())
                    self.assertEqual(self.events[-1], 'restored')

    def test_text_size_and_cancellation(self):
        path = self.receive('t', b'abc\x1a', filename='note', expected_size=3)
        self.assertEqual(path.read_bytes(), b'abc')
        self.assertEqual(self.events, ['sync', 'restored', 'authorized'])
        for end, message in (
            (b'\x1a', 'size mismatch'),
            (b'\x18', 'cancelled'),
            (b'\x1b', 'cancelled'),
        ):
            with self.subTest(end=end):
                with self.assertRaisesRegex(legacy.TransferFailure, message):
                    self.receive('t', b'ab' + end, expected_size=3)
                self.assertEqual(self.events, ['restored'])

    def test_sync_failure_prevents_ack_and_final_authorization(self):
        for protocol, data in (
            ('m', b'item 1 0\ra\r'),
            ('g', frame(0, b'item\0' + b'1') + frame(1, b'a') + b'\x04'),
            ('t', b'a\x1a'),
        ):
            with self.subTest(protocol=protocol):
                with self.assertRaisesRegex(OSError, 'sync failed'):
                    self.receive(protocol, data, sync_error=OSError('sync failed'))
                self.assertEqual(self.events[-2:], ['sync', 'restored'])


if __name__ == '__main__':
    unittest.main()
