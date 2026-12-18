"""ZMODEM relay boundaries independent of process scheduling and socket timing."""

import pathlib
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
import zmodem_connector as connector


class RelayTests(unittest.TestCase):
    def setUp(self):
        proc = Mock()
        proc.poll.return_value = None
        proc.stdin.fileno.return_value = 12
        proc.stdout.fileno.return_value = 13
        io = patch.object(connector, 'os')
        self.io = io.start()
        self.addCleanup(io.stop)
        selector = patch.object(connector, 'select')
        self.select = selector.start().select
        self.addCleanup(selector.stop)
        self.relay = connector.TransferRelay(proc, 10, 11)
        self.addCleanup(self.relay.close)

    def test_peer_reset_on_read_is_a_transfer_failure(self):
        self.select.return_value = ([10], [], [])
        self.io.read.side_effect = ConnectionResetError()
        with self.assertRaises(connector.TransferFailure) as failure:
            self.relay.step()
        self.assertIsInstance(failure.exception.__cause__, ConnectionResetError)
        self.assertFalse(self.relay.peer_eof)

    def test_peer_reset_on_write_does_not_consume_output(self):
        self.relay.to_peer.extend(b'pending')
        self.select.return_value = ([], [11], [])
        self.io.write.side_effect = ConnectionResetError()
        with self.assertRaises(connector.TransferFailure):
            self.relay.step()
        self.assertEqual(self.relay.to_peer, b'pending')

    def test_engine_errors_are_not_peer_disconnects(self):
        self.select.return_value = ([13], [], [])
        self.io.read.side_effect = ConnectionResetError()
        with self.assertRaises(ConnectionResetError):
            self.relay.step()
        self.relay.to_engine.extend(b'pending')
        self.select.return_value = ([], [12], [])
        self.io.write.side_effect = ConnectionResetError()
        with self.assertRaises(ConnectionResetError):
            self.relay.step()

    def test_clean_eof_drains_buffered_input(self):
        self.relay.to_engine.extend(b'data')
        self.select.return_value = ([10], [], [])
        self.io.read.return_value = b''
        self.assertFalse(self.relay.step())
        self.assertTrue(self.relay.peer_eof)
        self.assertFalse(self.relay.input_closed)
        self.select.return_value = ([], [12], [])
        self.io.write.return_value = 4
        self.relay.step()
        self.assertTrue(self.relay.input_closed)
        self.relay.proc.stdin.close.assert_called_once_with()


if __name__ == '__main__':
    unittest.main()
