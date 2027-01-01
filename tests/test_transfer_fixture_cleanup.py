"""Simulated transfer peers exercise cleanup without a live BBS or a subprocess."""

import hashlib
import pathlib
import subprocess
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, call, patch

import test_stage61_protocols as protocols
import test_stage64_zmodem as batch
import test_stage65_zmodem as private
import test_transfer_timeouts as watchdog
import test_zmodem as transfer
import test_zmodem_batch_resume as vault
import test_zmodem_mail as single
import test_zmodem_menu as menu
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


class LegacyPartnerCleanup(unittest.TestCase):
    def setUp(self):
        self.trace = Mock()
        self.thread = self.trace.thread
        self.thread.is_alive.return_value = False
        self.trace.local.fileno.return_value = 12

        def thread(*, target):
            self.thread.start.side_effect = target
            return self.thread

        self.factory = Mock(side_effect=thread)
        pair = self.trace.local, self.trace.remote
        for change in (
            patch('socket.socketpair', return_value=pair),
            patch.object(protocols, 'threading', SimpleNamespace(Thread=self.factory)),
        ):
            change.start()
            self.addCleanup(change.stop)

    def test_no_worker_owns_sockets_before_start(self):
        for stage in ('create', 'start'):
            with self.subTest(stage=stage):
                self.trace.reset_mock()
                failure = RuntimeError('peer')
                if stage == 'create':
                    self.factory.side_effect = failure
                else:
                    self.factory.side_effect = None
                    self.factory.return_value = self.thread
                    self.thread.start.side_effect = failure
                with self.assertRaisesRegex(RuntimeError, 'peer'):
                    protocols.fixture(self.fail, self.fail)
                self.trace.local.close.assert_called_once_with()
                self.trace.remote.close.assert_called_once_with()
                self.thread.join.assert_not_called()

    def test_interrupt_closes_local_then_joins_started_thread(self):
        action = Mock(side_effect=KeyboardInterrupt)
        with self.assertRaises(KeyboardInterrupt):
            protocols.fixture(action, self.trace.partner)
        action.assert_called_once_with(12)
        self.trace.partner.assert_called_once_with(self.trace.remote)
        self.trace.remote.close.assert_called_once_with()
        self.assertEqual(self.trace.mock_calls[-2:], [call.local.close(), call.thread.join(2)])

    def test_failed_close_still_joins(self):
        self.trace.local.close.side_effect = OSError('socket')
        with self.assertRaisesRegex(OSError, 'socket'):
            protocols.fixture(self.trace.action, self.trace.partner)
        self.assertEqual(self.thread.join.call_args_list, [call(5), call(2)])

    def test_partner_failure_propagates(self):
        error = ValueError('invalid frame')
        self.trace.partner.side_effect = error
        with self.assertRaises(AssertionError) as caught:
            protocols.fixture(self.trace.action, self.trace.partner)
        self.assertEqual(caught.exception.args, ([error],))
        self.trace.remote.close.assert_called_once_with()
        self.trace.local.close.assert_called_once_with()
        self.assertEqual(self.thread.join.call_args_list, [call(5), call(2)])

    def test_remote_close_error_is_not_a_success(self):
        error = OSError('peer socket')
        self.trace.remote.close.side_effect = error
        with self.assertRaises(AssertionError) as caught:
            protocols.fixture(self.trace.action, self.trace.partner)
        self.assertEqual(caught.exception.args, ([error],))
        self.trace.local.close.assert_called_once_with()


class WatchdogFixture(unittest.TestCase):
    def setUp(self):
        self.trace = Mock()
        self.trace.io.pipe.side_effect = [(11, 12), (13, 14)]
        self.worker = self.trace.worker
        self.worker.is_alive.return_value = False
        for change in (
            patch.object(watchdog, 'os', self.trace.io),
            patch.object(
                watchdog, 'threading', SimpleNamespace(Thread=Mock(return_value=self.worker))
            ),
            patch.object(watchdog, 'Wire', return_value=self.trace.wire),
            patch.object(watchdog, 'ZmodemProcess', return_value=self.trace.sender),
        ):
            change.start()
            self.addCleanup(change.stop)

    def check_closed(self, *fds):
        self.assertEqual(self.trace.io.close.call_args_list, [call(fd) for fd in fds])

    def test_second_pipe_failure_releases_first(self):
        self.trace.io.pipe.side_effect = [(11, 12), OSError('pipe')]
        with self.assertRaisesRegex(OSError, 'pipe'):
            watchdog.check_sender_timeout('.', 'sender', False)
        self.check_closed(11, 12)

    def test_thread_start_failure_does_not_join(self):
        self.worker.start.side_effect = RuntimeError('thread')
        with self.assertRaisesRegex(RuntimeError, 'thread'):
            watchdog.check_sender_timeout('.', 'sender', True)
        self.check_closed(11, 12, 14, 13)
        self.worker.join.assert_not_called()

    def test_failed_close_still_signals_eof_before_join(self):
        self.trace.sender._run.side_effect = watchdog.TransferFailure('idle', 'TIMEOUT')
        self.trace.io.close.side_effect = [OSError('close'), None, None, None]
        with self.assertRaisesRegex(OSError, 'close'):
            watchdog.check_sender_timeout('.', 'sender', True)
        self.check_closed(11, 12, 14, 13)
        events = self.trace.mock_calls
        self.assertLess(events.index(call.io.close(14)), events.index(call.worker.join(timeout=5)))
        self.assertLess(events.index(call.worker.join(timeout=5)), events.index(call.io.close(13)))

    def test_interrupted_receive_joins_before_closing(self):
        self.trace.wire.read.side_effect = KeyboardInterrupt
        with self.assertRaises(KeyboardInterrupt):
            watchdog.check_receiver_timeout()
        self.worker.join.assert_called_once_with(timeout=5)
        self.check_closed(11, 12)
        events = self.trace.mock_calls
        self.assertLess(events.index(call.worker.join(timeout=5)), events.index(call.io.close(11)))

    def test_silent_peer_cannot_be_accepted(self):
        self.trace.wire.read.side_effect = [b'y' * 8, b'y']
        with self.assertRaisesRegex(AssertionError, 'silent peer accepted'):
            watchdog.check_receiver_timeout()
        self.check_closed(11, 12)

    def test_blocked_drain_is_not_a_successful_timeout(self):
        self.worker.is_alive.return_value = True
        self.trace.sender._run.side_effect = watchdog.TransferFailure('idle', 'TIMEOUT')
        with self.assertRaises(TimeoutError):
            watchdog.check_sender_timeout('.', 'sender', True)
        self.check_closed(11, 12, 14, 13)


class TelnetReceiveTests(unittest.TestCase):
    @staticmethod
    def client(chunks, *, echo=True):
        with patch('socket.create_connection') as connect:
            client = menu.Telnet(7, echo=echo)
        connect.return_value.recv.side_effect = chunks
        return client

    def test_split_controls_and_escaped_bytes_keep_next_prompt(self):
        wire = (
            '日本'.encode()
            + b'\xff\xfb\x01\xff\xff\xff\xfa\x1f\x00\xff\xffA\xff\xf0'
            + b'\xff\xfd\x1fEND> tail'
        )
        for cut in range(1, len(wire)):
            with self.subTest(cut=cut):
                client = self.client([wire[:cut], wire[cut:]])
                client.receive()
                client.receive()
                self.assertEqual(client.wire, wire)
                self.assertEqual(client.until(b'> '), '日本'.encode() + b'\xffEND> ')
                self.assertEqual(client.buf, b'tail')
                self.assertEqual(client.options, [(251, 1), (253, 31)])
                self.assertEqual(
                    client.sock.sendall.call_args_list,
                    [call(b'\xff\xfd\x01'), call(b'\xff\xfb\x1f')],
                )

    def test_one_byte_chunks_and_disabled_echo(self):
        wire = b'A\xff\xfb\x01B\xff\xfc\x01\xff\xfe\x1fC\xff\xf1D'
        client = self.client([bytes([n]) for n in wire], echo=False)
        for _ in wire:
            client.receive()
        self.assertEqual(client.buf, b'ABCD')
        self.assertEqual(client.options, [(251, 1), (252, 1), (254, 31)])
        client.sock.sendall.assert_called_once_with(b'\xff\xfe\x01')

    def test_option_send_error_retains_only_decoded_prefix(self):
        wire = b'visible\xff\xfd\x00unprocessed'
        client = self.client([wire])
        client.sock.sendall.side_effect = OSError('reply')
        with self.assertRaisesRegex(OSError, 'reply'):
            client.receive()
        self.assertEqual(client.wire, wire)
        self.assertEqual(client.buf, b'visible')
        self.assertEqual(client.options, [(253, 0)])

    def test_full_read_and_mid_control_disconnect(self):
        block = b'A' * 8192
        client = self.client([block, b'B\xff', b''])
        with self.assertRaisesRegex(AssertionError, 'unexpected disconnect'):
            client.until(b'> ')
        self.assertEqual(client.buf, block + b'B')
        self.assertEqual(client.wire, block + b'B\xff')


class MenuRelayTests(unittest.TestCase):
    def setUp(self):
        self.client = Mock(sock=3, buf=b'')
        self.child = Mock()
        self.send = Mock()
        self.io = Mock()
        self.poll = Mock()
        self.clock = Mock()
        self.clock.monotonic.return_value = 1
        for name, stub in (('os', self.io), ('select', self.poll), ('time', self.clock)):
            hook = patch.object(menu, name, stub)
            hook.start()
            self.addCleanup(hook.stop)

    def relay(self, data=b''):
        menu._relay_peer(
            self.client, self.child, 7, 8, bytearray(data), self.send, deadline=2, send_rate=2
        )

    def test_short_input_then_broken_pipe_keeps_terminal_tail(self):
        writes = []
        effects = iter((BlockingIOError(), 2, BrokenPipeError()))

        def write(fd, data):
            self.assertEqual(fd, 7)
            writes.append(bytes(data))
            result = next(effects)
            if isinstance(result, Exception):
                raise result
            return result

        self.io.write.side_effect = write
        self.io.read.return_value = b''
        self.child.poll.side_effect = [None] * 4 + [0]
        self.poll.select.side_effect = [([], [7], []), ([], [7], []), ([8], [7], []), ([3], [], [])]
        self.client.receive.side_effect = lambda: setattr(self.client, 'buf', b'prompt')
        self.relay(b'OKtail')
        self.assertEqual(writes, [b'OKtail', b'OKtail', b'tail'])
        self.poll.select.assert_called_with([3], [], [], 0.02)
        self.send.assert_not_called()
        self.assertEqual(self.client.buf, b'tailprompt')

    def test_final_ack_drains_after_exit_without_rate_delay(self):
        self.child.poll.side_effect = [None, 0]
        self.poll.select.side_effect = [([8], [], [])] * 3
        self.io.read.side_effect = [b'data', b'OO', b'']
        self.relay()
        self.assertEqual(self.send.call_args_list, [call(b'data'), call(b'OO')])
        self.clock.sleep.assert_called_once_with(2)
        self.poll.select.assert_called_with([8], [], [], 0.05)

    def test_expired_peer_is_not_polled_for_more_io(self):
        self.child.poll.return_value = None
        self.clock.monotonic.return_value = 3
        with self.assertRaisesRegex(AssertionError, 'peer timed out'):
            self.relay()
        self.poll.select.assert_not_called()

    def test_unexpected_write_failure_stops_before_forwarding_output(self):
        self.child.poll.side_effect = [None, 0]
        self.poll.select.return_value = ([8], [7], [])
        self.io.write.side_effect = OSError('write')
        with self.assertRaisesRegex(OSError, 'write'):
            self.relay(b'input')
        self.io.read.assert_not_called()


class PersonalSshCleanup(unittest.TestCase):
    def test_connection_handshake_and_transport_close_failures_stop_the_server(self):
        for stage in ('connect', 'start_client', 'close'):
            with self.subTest(stage=stage):
                events = Mock()
                events.connect.return_value = events.transport
                if stage == 'connect':
                    events.connect.side_effect = OSError('connect')
                else:
                    events.transport.start_client.side_effect = OSError('start_client')
                    if stage == 'close':
                        events.transport.close.side_effect = OSError('close')
                transport_module = SimpleNamespace(port=lambda: 7)
                with (
                    patch.dict('sys.modules', {'test_ssh_transport': transport_module}),
                    patch.object(menu.subprocess, 'run'),
                    patch.object(menu, 'Server', return_value=events.server),
                    patch('ssh_screen.loopback_transport', events.connect),
                    self.assertRaisesRegex(OSError, stage) as caught,
                ):
                    menu.ssh_personal_check(
                        'runtime',
                        pathlib.Path('root'),
                        'notes',
                        'members',
                        'helper',
                        'spool',
                        'sz',
                        '.',
                    )
                events.connect.assert_called_once_with(7)
                events.server.close.assert_called_once_with()
                if stage == 'connect':
                    events.transport.close.assert_not_called()
                else:
                    self.assertEqual(
                        events.mock_calls[-2:], [call.transport.close(), call.server.close()]
                    )
                if stage == 'close':
                    self.assertEqual(str(caught.exception.__context__), 'start_client')


class MenuPeerCleanup(unittest.TestCase):
    def setUp(self):
        self.child = Mock()
        self.spawn = patch('subprocess.Popen', return_value=self.child)
        self.spawn.start()
        self.addCleanup(self.spawn.stop)

    def check_pipes(self):
        self.assertEqual(
            self.child.mock_calls[-3:],
            [call.stdin.close(), call.stdout.close(), call.stderr.close()],
        )

    def test_peer_already_finished(self):
        self.child.poll.return_value = 0
        with menu._transfer_peer('lsz', [], '.', None) as child:
            self.assertIs(child, self.child)
        self.child.kill.assert_not_called()
        self.child.wait.assert_not_called()
        self.check_pipes()

    def test_setup_interruption_bounds_wait(self):
        self.child.poll.return_value = None
        error = ConnectionError('relay setup')
        with (
            self.assertRaises(ConnectionError) as caught,
            menu._transfer_peer('lsz', [], '.', None),
        ):
            raise error
        self.assertIs(caught.exception, error)
        self.child.kill.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)
        self.check_pipes()

    def test_timeout_retries_only_a_running_child(self):
        for status in (None, -9):
            with self.subTest(status=status):
                self.child.reset_mock()
                self.child.poll.side_effect = [None, status]
                error = subprocess.TimeoutExpired('lsz', 5)
                self.child.wait.side_effect = [error, -9]
                with (
                    self.assertRaises(subprocess.TimeoutExpired) as caught,
                    menu._transfer_peer('lsz', [], '.', None),
                ):
                    pass
                self.assertIs(caught.exception, error)
                attempts = 2 if status is None else 1
                self.assertEqual(self.child.kill.call_count, attempts)
                self.assertEqual(self.child.wait.call_args_list, [call(timeout=5)] * attempts)
                self.check_pipes()

    def test_input_close_failure_does_not_skip_output_pipes(self):
        self.child.poll.return_value = 1
        self.child.stdin.close.side_effect = OSError('close')
        with self.assertRaisesRegex(OSError, 'close'), menu._transfer_peer('lrz', [], '.', []):
            pass
        self.check_pipes()


class BinaryPeerCleanup(unittest.TestCase):
    def setUp(self):
        self.trace = Mock()
        self.left, self.right = self.trace.left, self.trace.right
        self.left.fileno.return_value = 17
        self.entry, self.partner = self.trace.entry, self.trace.partner
        for child in (self.entry, self.partner):
            child.wait.return_value = 0
            child.poll.return_value = 0
        self.entry.stderr.read.return_value = b'Published file #7'
        self.trace.io.pipe.return_value = (18, 19)
        self.trace.io.write.side_effect = lambda fd, data: len(data)
        self.trace.spawn.side_effect = [self.entry, self.partner]
        for change in (
            patch.object(transfer, 'os', self.trace.io),
            patch.object(transfer, 'PASSWORD', 'fixture'),
            patch.object(transfer, 'spool_contents', return_value=[]),
            patch('socket.socketpair', return_value=(self.left, self.right)),
            patch('subprocess.Popen', self.trace.spawn),
        ):
            change.start()
            self.addCleanup(change.stop)

    def publish(self):
        transfer.check_cli_publication(SimpleNamespace(port=2222), 'lrz', 'lsz', 'spool', 'origin')

    def check_pair(self):
        self.left.close.assert_called_once_with()
        self.right.close.assert_called_once_with()

    def check_pipe(self):
        self.assertEqual(self.trace.io.close.call_args_list, [call(19), call(18)])

    def test_peer_spawn_failure(self):
        self.trace.spawn.side_effect = FileNotFoundError('sender')
        with self.assertRaisesRegex(FileNotFoundError, 'sender'):
            transfer.peer('lsz', [], '.', self.fail)
        self.check_pair()

    def test_peer_socket_close_failure_still_reaps(self):
        self.entry.poll.return_value = None
        self.right.close.side_effect = OSError('socket')
        with self.assertRaisesRegex(OSError, 'socket'):
            transfer.peer('lsz', [], '.', self.fail)
        self.check_pair()
        self.entry.terminate.assert_called_once_with()
        self.entry.wait.assert_called_once_with(timeout=2)
        self.entry.stderr.close.assert_called_once_with()

    def test_peer_action_error_survives_termination_timeout(self):
        self.entry.poll.return_value = None
        self.entry.wait.side_effect = [subprocess.TimeoutExpired('lsz', 2), -9]
        action = Mock(side_effect=ConnectionError('relay'))
        with self.assertRaisesRegex(ConnectionError, 'relay'):
            transfer.peer('lsz', [], '.', action)
        action.assert_called_once_with(17)
        self.check_pair()
        self.entry.terminate.assert_called_once_with()
        self.entry.kill.assert_called_once_with()
        self.assertEqual(self.entry.wait.call_args_list, [call(timeout=2), call(timeout=5)])
        self.entry.stderr.close.assert_called_once_with()

    def test_peer_result_and_exit_status(self):
        self.assertEqual(transfer.peer('lsz', [], '.', lambda fd: fd), 17)
        self.check_pair()
        self.entry.wait.assert_called_once_with(timeout=5)
        self.entry.terminate.assert_not_called()
        self.entry.stderr.close.assert_called_once_with()

    def test_peer_rejects_bad_exit_status(self):
        self.entry.wait.return_value = 1
        with self.assertRaises(AssertionError):
            transfer.peer('lsz', [], '.', lambda fd: fd)
        self.entry.stderr.read.assert_called_once_with()
        self.entry.stderr.close.assert_called_once_with()
        self.check_pair()

    def test_publication_preserves_descriptor_and_protocol_contract(self):
        self.publish()
        self.check_pair()
        self.check_pipe()
        self.trace.io.write.assert_called_once_with(19, b'fixture\n')
        first, second = self.trace.spawn.call_args_list
        command = first.args[0]
        self.assertEqual(command[command.index('--password-fd') + 1], '18')
        self.assertNotIn('fixture', command)
        self.assertEqual(first.kwargs['pass_fds'], (18,))
        for child, spawn, endpoint in (
            (self.entry, first, self.left),
            (self.partner, second, self.right),
        ):
            self.assertIs(spawn.kwargs['stdin'], endpoint)
            self.assertIs(spawn.kwargs['stdout'], endpoint)
            self.assertEqual(spawn.kwargs['stderr'], subprocess.PIPE)
            child.wait.assert_called_once_with(timeout=20)
            child.kill.assert_not_called()
            child.stderr.close.assert_called_once_with()

    def test_broken_pipe_before_spawn(self):
        self.trace.io.write.side_effect = BrokenPipeError('write')
        with self.assertRaisesRegex(BrokenPipeError, 'write'):
            self.publish()
        self.check_pair()
        self.check_pipe()
        self.trace.spawn.assert_not_called()

    def test_short_pipe_write_is_not_a_password(self):
        self.trace.io.write.side_effect = None
        self.trace.io.write.return_value = 2
        with self.assertRaises(OSError):
            self.publish()
        self.check_pair()
        self.check_pipe()
        self.trace.spawn.assert_not_called()

    def test_publication_entry_spawn_failure(self):
        self.trace.spawn.side_effect = FileNotFoundError('entry')
        with self.assertRaisesRegex(FileNotFoundError, 'entry'):
            self.publish()
        self.check_pair()
        self.check_pipe()

    def test_publication_partner_spawn_failure(self):
        self.entry.poll.return_value = None
        self.trace.spawn.side_effect = [self.entry, FileNotFoundError('sender')]
        with self.assertRaisesRegex(FileNotFoundError, 'sender'):
            self.publish()
        self.check_pair()
        self.check_pipe()
        self.entry.kill.assert_called_once_with()
        self.entry.wait.assert_called_once_with(timeout=5)
        self.entry.stderr.close.assert_called_once_with()

    def test_entry_cleanup_failure_still_reaps_partner(self):
        self.entry.wait.side_effect = subprocess.TimeoutExpired('entry', 20)
        self.entry.stderr.close.side_effect = OSError('pipe')
        self.partner.poll.return_value = None
        with self.assertRaisesRegex(OSError, 'pipe'):
            self.publish()
        self.partner.kill.assert_called_once_with()
        self.partner.stderr.close.assert_called_once_with()
        self.assertEqual(self.partner.wait.call_args_list, [call(timeout=20), call(timeout=5)])

    def test_terminal_snapshot_failure_releases_both_descriptors(self):
        tty = SimpleNamespace(openpty=Mock(return_value=(20, 21)))
        with (
            patch.dict('sys.modules', {'pty': tty}),
            patch.object(transfer, 'terminal_baseline', side_effect=OSError('snapshot')),
            self.assertRaisesRegex(OSError, 'snapshot'),
        ):
            transfer.check_timeout_cleanup(None, None, None, None, None)
        self.assertEqual(self.trace.io.close.call_args_list, [call(20), call(21)])

    def test_master_close_error_still_releases_slave(self):
        tty = SimpleNamespace(openpty=Mock(return_value=(20, 21)))
        self.trace.io.close.side_effect = [OSError('master'), None]
        with (
            patch.dict('sys.modules', {'pty': tty}),
            patch.object(transfer, 'terminal_baseline', side_effect=OSError('snapshot')),
            self.assertRaisesRegex(OSError, 'master'),
        ):
            transfer.check_timeout_cleanup(None, None, None, None, None)
        self.assertEqual(self.trace.io.close.call_args_list, [call(20), call(21)])

    def test_partial_session_setup_closes_clients_before_server(self):
        for stage in ('client', 'admin', 'directories'):
            with self.subTest(stage=stage):
                self.trace.reset_mock()
                error = ConnectionError('setup')
                outcomes = {
                    'client': [error],
                    'admin': [self.trace.client, error],
                    'directories': [self.trace.client, self.trace.admin],
                }
                with (
                    patch.object(transfer, 'ZmodemProcess'),
                    patch.object(transfer.subprocess, 'run'),
                    patch.object(transfer, 'register_users'),
                    patch.object(transfer, 'Server', return_value=self.trace.server),
                    patch.object(transfer, 'LineConnector', side_effect=outcomes[stage]),
                    patch.object(transfer, 'prepare_transfer_dirs', side_effect=error),
                    self.assertRaisesRegex(ConnectionError, 'setup'),
                ):
                    transfer.run('bbs', 'ctl', 'lrz', 'lsz')
                expected = [call.server.close()]
                if stage != 'client':
                    expected.insert(0, call.client.close())
                if stage == 'directories':
                    expected.insert(1, call.admin.close())
                self.assertEqual(self.trace.mock_calls, expected)

    def test_rejected_transfer_releases_peer_when_local_close_fails(self):
        for scenario in ('cancel', 'revoke'):
            with self.subTest(scenario=scenario):
                self.trace.reset_mock()
                self.left.close.side_effect = OSError('close')
                bbs = SimpleNamespace(port=2222)
                with (
                    patch.object(transfer.gateway, 'receive', side_effect=ValueError('rejected')),
                    self.assertRaisesRegex(OSError, 'close'),
                ):
                    if scenario == 'cancel':
                        transfer.check_cancellation(None, None, bbs, None, None, None)
                    else:
                        transfer.check_live_revocation(
                            None, None, 'lrz', 'lsz', bbs, None, None, None
                        )
                self.check_pair()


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
