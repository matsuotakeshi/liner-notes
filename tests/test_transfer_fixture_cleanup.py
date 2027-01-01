"""Simulated transfer peers exercise cleanup without a live BBS or a subprocess."""

import hashlib
import pathlib
import subprocess
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, call, patch

import test_stage64_zmodem as batch
import test_stage65_zmodem as private
import test_zmodem_batch_resume as vault
import test_zmodem_mail as single
import test_zupload_retry as retry
import zmodem_mail_fixture as mail


class MailCleanup(unittest.TestCase):
    def setUp(self):
        self.closed = []

    def connection(self, name):
        return SimpleNamespace(port=1234, close=lambda: self.closed.append(name))

    def test_partial_setup_closes_all_connections_and_server(self):
        for suite in (single, batch, private):
            for failed in range(5):
                with self.subTest(suite=suite.__name__, failed=failed):
                    self.closed.clear()
                    server = self.connection('server')
                    clients = [self.connection(index) for index in range(failed)]
                    connect = Mock(side_effect=[*clients, ConnectionError('fixture')])
                    with (
                        patch.object(
                            suite, 'start_mail_server', return_value=(server, None, None, None)
                        ),
                        patch.object(mail, 'Telnet', connect),
                        patch.object(mail, 'MailConnector', connect),
                        self.assertRaisesRegex(ConnectionError, 'fixture'),
                    ):
                        suite.run('runtime', 'vaultctl', 'lrz', 'lsz')
                    self.assertEqual(self.closed, [*range(failed), 'server'])

    def test_resume_closes_replacement_before_other_clients(self):
        server = self.connection('server')
        clients = [self.connection(i) for i in range(5)]
        connect = Mock(side_effect=clients)
        with (
            patch.object(mail, 'Telnet', connect),
            patch.object(mail, 'MailConnector', connect),
            mail.mail_sessions(server) as sessions,
        ):
            self.assertIs(sessions.raw.connector, sessions.writer)
            sessions.bob.close()
            sessions.bob = self.connection('replacement')
        self.assertEqual(self.closed, [0, 'replacement', 1, 2, 3, 4, 'server'])

    def test_close_failure_does_not_skip_other_clients_or_server(self):
        def fail():
            self.closed.append(0)
            raise OSError('close')

        server = self.connection('server')
        clients = [self.connection(i) for i in range(5)]
        clients[0].close = fail
        connect = Mock(side_effect=clients)
        with (
            patch.object(single, 'start_mail_server', return_value=(server, None, None, None)),
            patch.object(mail, 'Telnet', connect),
            patch.object(mail, 'MailConnector', connect),
            patch.object(mail.MailSessions, 'login', side_effect=ValueError('login')),
            self.assertRaisesRegex(OSError, 'close') as error,
        ):
            single.run('runtime', 'vaultctl', 'lrz', 'lsz')
        self.assertIsInstance(error.exception.__context__, ValueError)
        self.assertEqual(self.closed, [0, 1, 2, 3, 4, 'server'])


class ResumeCounter(unittest.TestCase):
    def exercise(self, suite, fail):
        send = Mock(return_value=3)
        session = SimpleNamespace(send=send, cmd=Mock(), until=Mock())
        payload = b'partially retained upload'
        first = b'first file'
        api = Mock()
        api.info.side_effect = [
            (len(data), hashlib.sha256(data).hexdigest())
            for data in ((first, payload) if suite is private else (payload,))
        ]

        def transfer(client, sender, options, source):
            self.assertEqual(client.send(b'abc'), 3)
            self.assertEqual(client.send(b'xyz'), 3)
            if fail:
                raise TimeoutError('peer')
            return (
                0,
                b'Private mail batch ready: 2 files' if suite is private else b'published',
                b'',
            )

        with tempfile.TemporaryDirectory() as folder, patch.object(suite, 'transfer', transfer):
            root = pathlib.Path(folder)

            def resume():
                if suite is private:
                    private.check_resume(session, 'lsz', root, root, api, first, payload)
                else:
                    sent = vault.check_resumed_upload(
                        session, 'lsz', 'file', root, api, payload, 10, root
                    )
                    self.assertEqual(sent, [6])

            if fail:
                with self.assertRaisesRegex(TimeoutError, 'peer'):
                    resume()
                api.info.assert_not_called()
            else:
                resume()
        self.assertIs(session.send, send)
        self.assertEqual(send.call_args_list, [call(b'abc'), call(b'xyz')])

    def test_send_restored(self):
        for suite in (private, vault):
            for fail in (False, True):
                with self.subTest(suite=suite.__name__, fail=fail):
                    self.exercise(suite, fail)


class UploadSenderCleanup(unittest.TestCase):
    def setUp(self):
        self.trace = Mock()
        self.proc = self.trace.proc
        self.proc.poll.return_value = None
        self.proc.wait.side_effect = self.reap
        self.client = self.trace.terminal
        self.client.buf = b'pending'
        for target in (
            patch('socket.socketpair', return_value=(self.trace.left, self.trace.right)),
            patch('subprocess.Popen', return_value=self.proc),
            patch.object(vault, '_wait_for_staged_receiver'),
        ):
            target.start()
            self.addCleanup(target.stop)

    def reap(self, timeout=None):
        self.proc.poll.return_value = -9
        return -9

    def exercise(self, suite, failure=None):
        with patch.object(suite, 'relay_until_cut', side_effect=failure):
            if suite is vault:
                vault.interrupt(self.client, 'lsz', '.', 'one', spool=None)
            else:
                retry.cut_sender(self.client, 'lsz', '.', 'one')
        self.trace.left.close.assert_called_once_with()
        self.trace.right.close.assert_called_once_with()

    def test_disconnect_closes_terminal_and_socket_before_termination(self):
        self.exercise(vault)
        self.assertEqual(
            self.trace.mock_calls[-4:],
            [
                call.terminal.close(),
                call.left.close(),
                call.proc.terminate(),
                call.proc.wait(timeout=5),
            ],
        )

    def test_retry_keeps_terminal_and_its_pending_input(self):
        self.exercise(retry)
        self.client.close.assert_not_called()
        self.assertEqual(self.client.buf, b'pending')
        self.proc.kill.assert_called_once_with()
        self.proc.wait.assert_called_once_with(timeout=5)

    def test_timeout_kills_and_reaps_the_sender_then_propagates(self):
        expired = subprocess.TimeoutExpired('lsz', 5)
        self.proc.wait.side_effect = [expired, -9]
        with self.assertRaises(subprocess.TimeoutExpired) as error:
            self.exercise(vault)
        self.assertIs(error.exception, expired)
        self.assertEqual(
            self.proc.mock_calls,
            [
                call.terminate(),
                call.wait(timeout=5),
                call.poll(),
                call.kill(),
                call.wait(timeout=5),
            ],
        )
        self.trace.left.close.assert_called_once_with()

    def test_failed_relay_still_bounds_retry_cleanup(self):
        with self.assertRaisesRegex(ConnectionError, 'relay'):
            self.exercise(retry, ConnectionError('relay'))
        self.trace.left.close.assert_called_once_with()
        self.client.close.assert_not_called()
        self.proc.kill.assert_called_once_with()
        self.proc.wait.assert_called_once_with(timeout=5)


if __name__ == '__main__':
    unittest.main()
