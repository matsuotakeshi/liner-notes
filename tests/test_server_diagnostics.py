"""Server harness failures retain evidence without weakening acceptance gates."""

import io
import os
from pathlib import Path
import subprocess
from threading import Thread
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, call, patch

from connection_fixture import (
    connected_clients,
    crash_with_clients,
    reconnect_client,
    station_client,
    tracked_connections,
)
import display_resource_fixture as display
import test_board
import test_listener_restart
import test_members
import test_runtime
from test_runtime import test_wait_timeout


class ImmediateThread:
    def __init__(self, target, daemon):
        self.target = target

    def start(self):
        self.target()

    def join(self, timeout):
        self.timeout = timeout


class WaitingThread(ImmediateThread):
    def start(self):
        pass  # synthetic live child that has not produced a startup line


def process(stdout='', stderr='', code=None):
    child = Mock(pid=1234, returncode=code)
    child.stdout = io.StringIO(stdout)
    child.stderr = io.StringIO(stderr)
    child.poll.return_value = code

    def kill():
        child.returncode = -9

    child.kill.side_effect = kill
    child.wait.side_effect = lambda timeout=None: child.returncode
    return child


def exited_server(stderr):
    server = object.__new__(test_board.Server)
    server.proc = process(stderr=stderr, code=0)
    server.expected_errors = []
    return server


class SshServerCleanupTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # The deterministic server tests also run on builders without Paramiko.
        with patch.dict('sys.modules', {'paramiko': Mock()}):
            import test_ssh_transport

            cls.ssh = test_ssh_transport

    def setUp(self):
        self.server = object.__new__(test_board.Server)
        self.child = self.server.proc = process()

    def stop(self, *clients, strict=True):
        self.ssh._close_ssh_server(clients, self.server, 'test-fingerprint', strict)

    def report(self, errors, code=0):
        def shutdown(timeout):
            self.child.returncode = code
            return '', errors

        self.child.communicate.side_effect = shutdown

    def test_authentication_log_and_transport_order(self):
        clients = Mock()
        self.report('SSH auth accepted slot=0\n')
        self.stop(clients.first, clients.second)
        self.assertEqual(clients.mock_calls, [call.first.close(), call.second.close()])
        self.child.terminate.assert_called_once_with()
        self.child.communicate.assert_called_once_with(timeout=10)
        self.child.kill.assert_not_called()

    def test_close_failure_still_stops_other_clients_and_server(self):
        first, second = Mock(), Mock()
        first.close.side_effect = OSError('transport')
        self.report('diagnostic\n')
        with self.assertRaisesRegex(OSError, 'transport'):
            self.stop(first, second, strict=False)
        second.close.assert_called_once_with()
        self.child.communicate.assert_called_once_with(timeout=10)
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_stop_errors_preserve_failure_and_reap_child(self):
        for method, error in (
            ('terminate', OSError('terminate')),
            ('communicate', subprocess.TimeoutExpired('runtime', 10)),
        ):
            with self.subTest(method=method):
                child = self.server.proc = process()
                getattr(child, method).side_effect = error
                with self.assertRaises(type(error)) as caught:
                    self.stop()
                self.assertIs(caught.exception, error)
                child.kill.assert_called_once_with()
                child.wait.assert_called_once_with()
                self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_reject_bad_exit_unexpected_diagnostics_and_credentials(self):
        for code, errors, strict in (
            (1, '', False),
            (0, 'unexpected', True),
            (0, self.ssh.PASSWORD, False),
            (0, 'test-fingerprint', False),
        ):
            with self.subTest(code=code, strict=strict):
                self.child = self.server.proc = process()
                self.report(errors, code)
                with self.assertRaises(AssertionError):
                    self.stop(strict=strict)
                self.child.kill.assert_not_called()

    def test_restart_releases_only_opened_clients_at_every_stage(self):
        for phase in ('connect', 'login', 'send', 'expect', 'close', 'complete'):
            with self.subTest(phase=phase):
                events = Mock()
                server = events.server
                server.port = 1234
                client = events.client
                events.connect.return_value = client
                if phase != 'complete':
                    owner = events if phase in ('connect', 'login') else client
                    getattr(owner, phase).side_effect = OSError(phase)
                with (
                    patch.object(self.ssh, 'Server', return_value=server),
                    patch.object(self.ssh, 'Raw', events.connect),
                    patch.object(self.ssh, 'auth', events.login),
                ):
                    if phase == 'complete':
                        self.ssh.check_user_log_restart('runtime', Path('root'))
                        events.login.assert_called_once_with(client, 'alice')
                        client.send.assert_called_once_with(b'PING\n')
                        client.expect.assert_called_once_with(b'PONG')
                    else:
                        with self.assertRaisesRegex(OSError, phase):
                            self.ssh.check_user_log_restart('runtime', Path('root'))
                events.connect.assert_called_once_with(1234)
                server.close.assert_called_once_with()
                if phase == 'connect':
                    client.close.assert_not_called()
                else:
                    self.assertEqual(
                        events.mock_calls[-2:], [call.client.close(), call.server.close()]
                    )


class DisplayConnectionTests(unittest.TestCase):
    def setUp(self):
        self.child = MagicMock()
        self.child.__enter__.return_value = self.child
        self.child.__exit__.side_effect = self.close_pipes
        self.child.stdout = io.BytesIO(b'LISTEN 127.0.0.1 4321\n')
        self.child.stderr = io.BytesIO(b'fixture failure')
        self.child.poll.return_value = None
        self.peer = MagicMock()
        self.peer.__enter__.return_value = self.peer
        self.launch = patch.object(subprocess, 'Popen', return_value=self.child)
        self.dial = patch.object(display.socket, 'create_connection', return_value=self.peer)

    def close_pipes(self, *exc):
        self.child.stdout.close()
        self.child.stderr.close()

    def probe(self, interactive=True):
        with self.launch as launch, self.dial as dial:
            try:
                return display.connect('runtime', ['--menu'], interactive)
            finally:
                launch.assert_called_once_with(
                    ['runtime', '--menu', '0'], stdout=subprocess.PIPE, stderr=subprocess.PIPE
                )
                self.dial_calls = dial.call_args_list

    def assert_reaped(self):
        self.child.terminate.assert_called_once_with()
        self.child.wait.assert_called_with(timeout=5)
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_menu_reads_both_prompts_and_returns_only_greeting(self):
        self.peer.recv.side_effect = [b'Welcome >', b' ', b'PON', b'G\r\n> ']
        self.assertEqual(self.probe(), b'Welcome > ')
        self.assertEqual(self.dial_calls, [call(('127.0.0.1', 4321), timeout=5)])
        self.peer.sendall.assert_called_once_with(b'PING\r\n')
        self.child.kill.assert_not_called()
        self.assert_reaped()

    def test_noninteractive_ping_needs_no_prompt(self):
        self.peer.recv.side_effect = [b'PO', b'NG\r\n']
        self.assertEqual(self.probe(False), b'PONG\r\n')
        self.peer.sendall.assert_called_once_with(b'PING\r\n')
        self.assert_reaped()

    def test_failed_start_preserves_exit_diagnostics(self):
        self.child.stdout = io.BytesIO(b'invalid\n')
        self.child.poll.return_value = 1
        with self.assertRaisesRegex(AssertionError, 'fixture failure'):
            self.probe()
        self.assertEqual(self.dial_calls, [])
        self.assert_reaped()

    def test_missing_startup_line_stops_writer_before_pipe_close(self):
        def wait(timeout):
            self.assertFalse(self.child.stdout.closed)
            return 0

        self.child.wait.side_effect = wait
        with (
            patch.object(display, 'read_peer_line', side_effect=TimeoutError('startup')) as read,
            self.assertRaisesRegex(TimeoutError, 'startup'),
        ):
            self.probe()
        read.assert_called_once_with(self.child.stdout, timeout=30)
        self.assertEqual(self.dial_calls, [])
        self.assert_reaped()

    def test_missing_pong_is_not_accepted(self):
        self.peer.recv.side_effect = [b'> ', b'ERROR\r\n> ']
        with self.assertRaises(AssertionError):
            self.probe()
        self.peer.__exit__.assert_called_once()
        self.assert_reaped()

    def test_failed_stop_is_reported_after_forced_reap(self):
        self.peer.recv.return_value = b'PONG\r\n'
        self.child.terminate.side_effect = OSError('stop')
        with self.assertRaisesRegex(OSError, 'stop'):
            self.probe(False)
        self.child.kill.assert_called_once_with()
        self.assert_reaped()

    def test_stop_timeout_has_no_unbounded_second_wait(self):
        self.peer.recv.return_value = b'PONG\r\n'
        self.child.wait.side_effect = [subprocess.TimeoutExpired('runtime', 5), -9]
        with self.assertRaises(subprocess.TimeoutExpired):
            self.probe(False)
        self.child.kill.assert_called_once_with()
        self.assertEqual(self.child.wait.call_args_list, [call(timeout=5), call(timeout=5)])
        self.child.__exit__.assert_not_called()
        self.assert_reaped()


class ConnectionFixtureTests(unittest.TestCase):
    def test_mixed_connections_close_in_order_after_partial_setup(self):
        closed = []

        def disconnect(name):
            closed.append(name)
            if name == 'terminal':
                raise OSError('disconnect')

        terminal = SimpleNamespace(close=lambda: disconnect('terminal'))
        transfer = SimpleNamespace(close=lambda: disconnect('transfer'))
        with self.assertRaisesRegex(OSError, 'disconnect') as error:
            with tracked_connections() as track:
                self.assertIs(track(terminal), terminal)
                self.assertIs(track(transfer), transfer)
                raise RuntimeError('setup')
        self.assertIsInstance(error.exception.__context__, RuntimeError)
        self.assertEqual(closed, ['terminal', 'transfer'])

    def test_single_connection_releases_server_on_failure(self):
        for stage in ('connect', 'operation', 'close'):
            with self.subTest(stage=stage):
                closed = []

                def close_client():
                    closed.append('client')
                    if stage == 'close':
                        raise OSError(stage)

                server = SimpleNamespace(port=1234, close=lambda: closed.append('server'))
                client = SimpleNamespace(close=close_client)
                factory = Mock(return_value=client)
                if stage == 'connect':
                    factory.side_effect = OSError(stage)
                with self.assertRaisesRegex(OSError, stage):
                    with station_client(server, factory) as current:
                        self.assertIs(current, client)
                        if stage == 'operation':
                            raise OSError(stage)
                factory.assert_called_once_with(server.port)
                self.assertEqual(closed, ['server'] if stage == 'connect' else ['client', 'server'])

    def test_writer_crashes_before_partial_connections_close(self):
        events = []
        server = SimpleNamespace(port=1234, close=lambda **kw: events.append(kw))
        first = SimpleNamespace(close=lambda: events.append('first'))
        factory = Mock(side_effect=[first, ConnectionError('second')])
        with self.assertRaisesRegex(ConnectionError, 'second'):
            with crash_with_clients(server, factory, 2):
                self.fail('partial client group was exposed')
        self.assertEqual(events, [{'crash': True}, 'first'])

    def test_crash_failure_still_releases_reconnected_group(self):
        events = []

        def stop(*, crash):
            events.append(crash)
            raise OSError('stop')

        def client(name):
            return SimpleNamespace(close=lambda: events.append(name))

        server = SimpleNamespace(port=1234, close=stop)
        factory = Mock(side_effect=[client(name) for name in ('old', 'peer', 'new')])
        with self.assertRaisesRegex(OSError, 'stop') as error:
            with crash_with_clients(server, factory, 2) as clients:
                reconnect_client(clients, clients[0], factory, server.port)
                raise RuntimeError('operation')
        self.assertIsInstance(error.exception.__context__, RuntimeError)
        self.assertEqual(events, ['old', True, 'new', 'peer'])

    def test_new_session_is_owned_before_authentication(self):
        original, replacement, guest = Mock(), Mock(), Mock()
        factory = Mock(side_effect=[original, guest, replacement])
        with self.assertRaisesRegex(OSError, 'login'):
            with connected_clients(factory, 1234, 2) as clients:
                current = reconnect_client(clients, original, factory, 1234)
                self.assertIs(current, replacement)
                raise OSError('login')
        for client in (original, replacement, guest):
            client.close.assert_called_once_with()

    def test_partial_group_closes_every_open_client(self):
        first, second = Mock(), Mock()
        factory = Mock(side_effect=[first, second, OSError('connect')])
        with self.assertRaisesRegex(OSError, 'connect'):
            with connected_clients(factory, 1234, 3):
                self.fail('partial client group was exposed')
        first.close.assert_called_once_with()
        second.close.assert_called_once_with()

    def test_failed_group_cleanup_preserves_connection_error(self):
        first = Mock()
        first.close.side_effect = OSError('disconnect')
        failure = ConnectionError('second connection')
        factory = Mock(side_effect=[first, failure])
        with self.assertRaisesRegex(OSError, 'disconnect') as error:
            with connected_clients(factory, 1234, 2):
                self.fail('partial client group was exposed')
        self.assertIs(error.exception.__context__, failure)
        first.close.assert_called_once_with()

    def test_replacement_keeps_shutdown_position(self):
        closed = []

        def client(name):
            return SimpleNamespace(close=lambda: closed.append(name))

        factory = Mock(side_effect=[client(name) for name in ('admin', 'reader', 'guest', 'new')])
        with connected_clients(factory, 1234, 3) as clients:
            replacement = reconnect_client(clients, clients[1], factory, 1234)
            self.assertIs(clients[1], replacement)
            self.assertEqual(closed, ['reader'])
        self.assertEqual(closed, ['reader', 'admin', 'new', 'guest'])

    def test_failed_reconnect_does_not_close_twice(self):
        for stage in ('close', 'connect'):
            with self.subTest(stage=stage):
                original, peer = Mock(), Mock()
                if stage == 'close':
                    original.close.side_effect = OSError('close')
                factory = Mock(side_effect=[original, peer, OSError('connect')])
                with self.assertRaisesRegex(OSError, stage):
                    with connected_clients(factory, 1234, 2) as clients:
                        reconnect_client(clients, original, factory, 1234)
                original.close.assert_called_once_with()
                peer.close.assert_called_once_with()
                self.assertEqual(factory.call_count, 2 if stage == 'close' else 3)

    def test_cleanup_continues_after_one_close_fails(self):
        first, second = Mock(), Mock()
        first.close.side_effect = OSError('close')
        with self.assertRaisesRegex(OSError, 'close'):
            with connected_clients(Mock(side_effect=[first, second]), 1234, 2):
                pass
        first.close.assert_called_once_with()
        second.close.assert_called_once_with()


class ListenerHarnessTests(unittest.TestCase):
    def start(self, child, thread=ImmediateThread):
        with patch('subprocess.Popen', return_value=child), patch('threading.Thread', thread):
            return test_listener_restart.start('server', '127.0.0.1', 4321)

    def test_restart_keeps_live_pipes_until_successful_stop(self):
        child = process('LISTEN 127.0.0.1 4321\n')
        p, bound = self.start(child)
        self.assertEqual(bound, 4321)
        self.assertFalse(child.stderr.closed or child.stdout.closed)

        def stopped():
            child.returncode = 0

        child.terminate.side_effect = stopped
        test_listener_restart.stop(p)
        child.terminate.assert_called_once_with()
        child.wait.assert_called_once_with(timeout=10)
        child.kill.assert_not_called()
        self.assertTrue(child.stderr.closed and child.stdout.closed)

    def test_restart_timeout_keeps_empty_lines_and_stderr(self):
        child = process(stderr='delayed start')
        with patch.object(WaitingThread, 'join', autospec=True) as joined:
            with self.assertRaises(AssertionError) as error:
                self.start(child, WaitingThread)
        self.assertEqual(joined.call_args.args[1], 10)
        self.assertEqual(error.exception.args[0], ('127.0.0.1', 4321, [], 'delayed start'))
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with(timeout=5)
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_restart_reader_error_reaches_the_caller(self):
        child = process()
        failure = OSError('listener read')
        child.stdout.readline = Mock(side_effect=failure)
        with (
            patch('subprocess.Popen', return_value=child),
            patch('threading.excepthook') as unhandled,
            self.assertRaises(OSError) as error,
        ):
            test_listener_restart.start('server', '127.0.0.1', 4321)
        self.assertIs(error.exception, failure)
        unhandled.assert_not_called()
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with(timeout=5)
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_restart_reaps_when_reader_thread_cannot_start(self):
        child = process()
        with self.assertRaisesRegex(RuntimeError, 'reader'):
            self.start(child, Mock(side_effect=RuntimeError('reader')))
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with(timeout=5)
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_restart_preserves_evidence_after_failed_startup(self):
        for line, problem in (
            ('', 'bind failed'),
            ('LISTEN 127.0.0.1 4322\n', '4322'),
            ('LISTEN 127.0.0.1 wrong\n', 'wrong'),
            ('LISTEN 0.0.0.0 4321\n', '0.0.0.0'),
        ):
            child = process(line, 'bind failed')
            with self.subTest(line=line):
                with self.assertRaisesRegex((AssertionError, ValueError), problem):
                    self.start(child)
                child.kill.assert_called_once_with()
                child.wait.assert_called_once_with(timeout=5)
                self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_restart_still_checks_status_and_stderr_after_early_exit(self):
        for code, errors in ((1, ''), (0, 'failed stop')):
            child = process(stderr=errors, code=code)
            with self.subTest(code=code):
                with self.assertRaises(AssertionError) as error:
                    test_listener_restart.stop(child)
                self.assertEqual(error.exception.args[0], (code, errors))
                child.terminate.assert_not_called()
                self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_restart_cleanup_does_not_mask_stop_errors(self):
        for failure in (OSError('terminate'), subprocess.TimeoutExpired('server', 10)):
            child = process()
            if isinstance(failure, OSError):
                child.terminate.side_effect = failure
            else:
                child.wait.side_effect = [failure, -9]
            with self.subTest(failure=failure):
                with self.assertRaises(type(failure)) as error:
                    test_listener_restart.stop(child)
                self.assertIs(error.exception, failure)
                child.kill.assert_called_once_with()
                child.wait.assert_called_with(timeout=5)
                self.assertTrue(child.stdout.closed and child.stderr.closed)


class RuntimeClientGroupTests(unittest.TestCase):
    def setUp(self):
        self.peers = []
        self.closed = []
        self.anchor = Mock()
        self.fail_close = None

    def open_peer(self, port):
        self.assertEqual(port, 4321)
        number = len(self.peers)
        peer = Mock(greeting=str(number))
        peer.sock.recv.return_value = b''
        self.peers.append(peer)

        def close():
            self.closed.append(number)
            if self.fail_close == number:
                raise OSError('failed close')

        peer.close.side_effect = close
        return peer

    def run_case(self, case, open_peer=None):
        args = (4321, self.anchor) if case is test_runtime.slot_counts else (4321,)
        with (
            patch.object(test_runtime, 'Client', side_effect=open_peer or self.open_peer),
            patch('sys.stdout', io.StringIO()),
        ):
            case(*args)

    def test_all_opened_clients_close_after_first_close_error(self):
        self.fail_close = 0
        for case, count in (
            (test_runtime.simultaneous_timers, 4),
            (test_runtime.slot_counts, 4),
            (test_runtime.slot_tail, 17),
            (test_runtime.sparse_peers, 9),
            (test_runtime.listener_churn, 6),
        ):
            with self.subTest(case=case.__name__):
                self.peers.clear()
                self.closed.clear()
                with self.assertRaisesRegex(OSError, 'failed close'):
                    self.run_case(case)
                self.assertCountEqual(self.closed, range(count))
                self.anchor.close.assert_not_called()

    def test_churn_releases_both_groups_after_partial_accept(self):
        def accept(port):
            if len(self.peers) == 5:
                raise ConnectionError('accept')
            return self.open_peer(port)

        self.fail_close = 1
        with self.assertRaisesRegex(OSError, 'failed close') as error:
            self.run_case(test_runtime.listener_churn, accept)
        self.assertIsInstance(error.exception.__context__, ConnectionError)
        self.assertEqual(self.closed, list(range(5)))

    def test_mid_turn_failure_never_closes_a_retired_peer_again(self):
        def accept(port):
            peer = self.open_peer(port)
            if len(self.peers) == 2:
                peer.expect.side_effect = AssertionError('tail')
            return peer

        with self.assertRaisesRegex(AssertionError, 'tail'):
            self.run_case(test_runtime.listener_churn, accept)
        self.assertCountEqual(self.closed, range(6))

    def test_churn_reuses_slots_only_after_checking_old_replies(self):
        self.run_case(test_runtime.listener_churn)
        self.assertEqual(len(self.peers), 22)
        self.assertCountEqual(self.closed, range(22))
        for slot in (1, 3):
            old = self.peers[slot]
            old.expect.assert_has_calls([call(f'{turn}-{slot}-tail'.encode()) for turn in range(9)])
            old.quit.assert_called_once_with()
        for new in self.peers[4:]:
            new.send.assert_any_call(b'PING\nWHO\n')
            new.expect.assert_has_calls([call(b'PONG'), call(b'WHO 4')])
        for index in [0, 2, *range(4, 20)]:
            self.peers[index].expect_goodbye.assert_called_once_with()


class SlowReaderTests(unittest.TestCase):
    def setUp(self):
        self.slow = Mock()
        self.peer = Mock()
        self.writer = Mock()
        self.writer.is_alive.return_value = False
        self.events = []
        self.slow.close.side_effect = lambda: self.events.append('close')
        self.writer.join.side_effect = lambda seconds: self.events.append(('join', seconds))

    def run_check(self, elapsed=0.5):
        with (
            patch.object(test_runtime, 'time') as clock,
            patch('threading.Thread', return_value=self.writer),
            patch('sys.stdout', io.StringIO()),
        ):
            clock.monotonic.side_effect = [0, elapsed]
            test_runtime.check_slow_reader(lambda: self.slow, self.peer)
            clock.sleep.assert_called_once_with(0.2)

    def test_ping_latency_and_writer_deadlines_are_retained(self):
        self.run_check()
        self.writer.start.assert_called_once_with()
        self.assertEqual(self.peer.send.call_args_list, [call(b'PING\n')] * 10)
        self.assertEqual(self.peer.expect.call_args_list, [call(b'PONG')] * 10)
        self.assertEqual(self.events, ['close', ('join', 3)])

    def test_failed_start_closes_without_joining(self):
        self.writer.start.side_effect = RuntimeError('start')
        with self.assertRaisesRegex(RuntimeError, 'start'):
            self.run_check()
        self.assertEqual(self.events, ['close'])
        self.writer.join.assert_not_called()

    def test_stalled_peer_still_closes_and_joins(self):
        with self.assertRaisesRegex(AssertionError, 'starved'):
            self.run_check(1)
        self.assertEqual(self.events, ['close', ('join', 3)])

    def test_ping_and_close_errors_are_preserved_after_join(self):
        self.peer.expect.side_effect = ValueError('reply')
        self.slow.close.side_effect = OSError('close')
        with self.assertRaisesRegex(OSError, 'close') as error:
            self.run_check()
        self.assertIsInstance(error.exception.__context__, ValueError)
        self.writer.join.assert_called_once_with(3)

    def test_running_writer_cannot_pass(self):
        self.writer.is_alive.return_value = True
        with self.assertRaisesRegex(AssertionError, 'writer'):
            self.run_check()
        self.assertEqual(self.events, ['close', ('join', 3)])


class RuntimeProbeTests(unittest.TestCase):
    def setUp(self):
        self.child = process('LISTEN 127.0.0.1 5432\n', 'warning\n')
        self.events = []
        self.child.terminate.side_effect = lambda: self.events.append('terminate')
        self.stderr = io.StringIO()
        for hook in (
            patch('subprocess.Popen', return_value=self.child),
            patch('threading.Thread', ImmediateThread),
            patch('sys.stderr', self.stderr),
        ):
            hook.start()
            self.addCleanup(hook.stop)

    def session(self, number):
        peer = Mock(greeting=f'RTBBS-PROBE {number}'.encode())
        peer.close.side_effect = lambda: self.events.append(number)
        return peer

    def run_capacity(self, clients, *, reset=False):
        with (
            patch.object(test_runtime, 'Client', side_effect=clients),
            patch('socket.create_connection') as refused,
            patch('sys.stdout', io.StringIO()),
        ):
            reply = refused.return_value.__enter__.return_value.recv
            if reset:
                reply.side_effect = ConnectionResetError
            else:
                reply.return_value = b''
            test_runtime.slot_capacity('server')
            self.assertEqual(reply.call_args_list, [call(1)] * 6)

    def test_capacity_keeps_anchor_and_alternates_replaced_slots(self):
        clients = [self.session(number) for number in range(1, 10)]
        self.run_capacity(clients, reset=True)
        self.assertEqual(self.events, [1, 3, 4, 5, 6, 7, 8, 2, 9, 'terminate'])
        for peer in clients:
            peer.quit.assert_called_once_with()
        for turn in range(6):
            clients[1].expect.assert_any_call(f'queued-{turn}-tail'.encode())

    def test_capacity_releases_live_clients_if_queued_reply_is_lost(self):
        clients = [self.session(number) for number in range(1, 4)]
        failure = AssertionError('queued tail')
        clients[1].expect.side_effect = [None, failure]
        with self.assertRaises(AssertionError) as error:
            self.run_capacity(clients)
        self.assertIs(error.exception, failure)
        self.assertEqual(self.events, [1, 2, 3, 'terminate'])

    def test_capacity_tracks_retiring_slot_until_quit_succeeds(self):
        clients = [self.session(number) for number in range(1, 4)]
        clients[0].quit.side_effect = OSError('quit')
        with self.assertRaisesRegex(OSError, 'quit'):
            self.run_capacity(clients)
        self.assertEqual(self.events, [1, 2, 3, 'terminate'])

    def test_capacity_releases_remaining_clients_if_second_replacement_fails(self):
        clients = [self.session(number) for number in range(1, 5)]
        with self.assertRaisesRegex(ConnectionError, 'accept'):
            self.run_capacity([*clients, ConnectionError('accept')])
        self.assertEqual(self.events, [1, 3, 4, 2, 'terminate'])

    def run_timer_session(self, clients):
        unrelated = (
            'check_startup_and_limits',
            'slot_tail',
            'listener_churn',
            'slot_counts',
            'check_raw_defaults',
            'check_partial_input',
            'check_timer_isolation',
            'check_echo_sequence',
            'check_overlong_input',
            'check_slow_reader',
            'check_pipelines_and_peers',
        )
        with (
            patch.multiple(test_runtime, **{name: Mock() for name in unrelated}),
            patch.object(test_runtime, 'Client', side_effect=clients),
            patch('time.sleep') as pause,
            patch('sys.stdout', io.StringIO()),
        ):
            test_runtime.run('server')
            pause.assert_called_once_with(1.3)

    def test_timer_retirement_preserves_order_of_live_sessions(self):
        first, peer, fresh = [self.session(number) for number in range(1, 4)]
        self.run_timer_session([first, peer, fresh])
        first.expect.assert_called_once_with(b'WAITING')
        self.assertEqual(fresh.expect.call_args_list, [call(b'fresh'), call(b'PONG')])
        self.assertEqual(self.events, [1, 2, 3, 'terminate'])

    def test_timer_failure_does_not_close_retired_client_again(self):
        first, peer = self.session(1), self.session(2)
        with self.assertRaisesRegex(ConnectionError, 'fresh'):
            self.run_timer_session([first, peer, ConnectionError('fresh')])
        self.assertEqual(self.events, [1, 2, 'terminate'])

    def test_probe_timeout_keeps_empty_startup_and_stops_server(self):
        with (
            patch('threading.Thread', WaitingThread),
            patch.object(WaitingThread, 'join', autospec=True) as joined,
            self.assertRaises(AssertionError) as error,
            test_runtime.probe('server'),
        ):
            self.fail('entered probe before readiness')
        self.assertEqual(joined.call_args.args[1], 5)
        self.assertEqual(error.exception.args, ([],))
        self.assertEqual(self.events, ['terminate'])
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_probe_reader_error_is_not_lost_as_a_startup_timeout(self):
        failure = UnicodeError('invalid startup text')
        self.child.stdout.readline = Mock(side_effect=failure)
        with (
            patch('threading.Thread', Thread),
            patch('threading.excepthook') as unhandled,
            self.assertRaises(UnicodeError) as error,
            test_runtime.probe('server'),
        ):
            self.fail('entered probe after a read error')
        self.assertIs(error.exception, failure)
        unhandled.assert_not_called()
        self.assertEqual(self.events, ['terminate'])
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_probe_keeps_client_order_and_shutdown_diagnostics(self):
        with test_runtime.probe('server') as (port, clients):
            self.assertEqual(port, 5432)
            clients.extend(SimpleNamespace(close=lambda i=i: self.events.append(i)) for i in (1, 2))
        self.assertEqual(self.events, [1, 2, 'terminate'])
        self.child.wait.assert_called_once_with(timeout=3)
        self.assertIn('warning', self.stderr.getvalue())
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_probe_reaps_and_closes_remaining_clients_after_disconnect_error(self):
        with self.assertRaisesRegex(OSError, 'disconnect') as error:
            with test_runtime.probe('server') as (_, clients):
                clients.append(SimpleNamespace(close=Mock(side_effect=OSError('disconnect'))))
                clients.append(SimpleNamespace(close=lambda: self.events.append('last')))
                raise ValueError('operation')
        self.assertIsInstance(error.exception.__context__, ValueError)
        self.assertEqual(self.events, ['last', 'terminate'])
        self.child.wait.assert_called_once_with(timeout=3)
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_probe_failed_termination_preserves_error_and_forces_cleanup(self):
        self.child.terminate.side_effect = OSError('terminate')
        with self.assertRaisesRegex(OSError, 'terminate'):
            with test_runtime.probe('server'):
                pass
        self.child.kill.assert_called_once_with()
        self.child.wait.assert_called_once_with(timeout=5)
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)

    def test_probe_retains_grace_period_then_limits_kill_wait(self):
        self.child.wait.side_effect = [subprocess.TimeoutExpired('server', 3), -9]
        with test_runtime.probe('server'):
            pass
        self.child.kill.assert_called_once_with()
        self.assertEqual(self.child.wait.call_args_list, [call(timeout=3), call(timeout=5)])
        self.assertIn('warning', self.stderr.getvalue())
        self.assertTrue(self.child.stdout.closed and self.child.stderr.closed)


class DiagnosticsTests(unittest.TestCase):
    def setUp(self):
        env = patch.dict(os.environ, {}, clear=True)
        env.start()
        self.addCleanup(env.stop)

    def test_timeout_override_is_bounded(self):
        self.assertEqual(test_wait_timeout('LINER_TEST_AUTH_TIMEOUT', 10), 10)
        for value in ('30', '120', '0.5'):
            with patch.dict(os.environ, {'LINER_TEST_AUTH_TIMEOUT': value}):
                self.assertEqual(test_wait_timeout('LINER_TEST_AUTH_TIMEOUT', 10), float(value))
        for value in ('0', '-1', '121', 'inf', 'nan', 'invalid'):
            with (
                patch.dict(os.environ, {'LINER_TEST_AUTH_TIMEOUT': value}),
                self.assertRaises(ValueError),
            ):
                test_wait_timeout('LINER_TEST_AUTH_TIMEOUT', 10)

    def test_auth_uses_override_and_still_requires_login_response(self):
        for value, expected in ((None, 10), ('30', 30)):
            client = Mock()
            client.line.return_value = b'PASSWORD'
            env = {} if value is None else {'LINER_TEST_AUTH_TIMEOUT': value}
            with patch.dict(os.environ, env):
                test_members.auth(client, 'bob', True)
                client.sock.settimeout.assert_called_once_with(expected)
                client.expect.assert_called_once_with(b'LOGGED IN bob')
                client.expect.side_effect = TimeoutError('still stalled')
                with self.assertRaises(TimeoutError):
                    test_members.auth(client, 'bob', True)

    def test_observed_exit_keeps_status_and_diagnostic_until_checked(self):
        server = object.__new__(test_board.Server)
        child = server.proc = process(stderr='userlog: failure', code=23)
        with server.observe_exit() as proc:
            self.assertEqual(proc.wait(timeout=5), 23)
            self.assertEqual(proc.stderr.read(), 'userlog: failure')
        child.kill.assert_not_called()
        child.wait.assert_called_once_with(timeout=5)
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_exit_timeout_is_not_a_successful_fault_probe(self):
        server = object.__new__(test_board.Server)
        child = server.proc = process()
        timeout = subprocess.TimeoutExpired('test', 5)
        child.wait.side_effect = [timeout, -9]
        with self.assertRaises(subprocess.TimeoutExpired) as caught:
            with server.observe_exit() as proc:
                proc.wait(timeout=5)
        self.assertIs(caught.exception, timeout)
        child.kill.assert_called_once_with()
        self.assertEqual(child.wait.call_count, 2)
        child.wait.assert_called_with()
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_missing_exit_observation_fails_and_reaps_the_writer(self):
        server = object.__new__(test_board.Server)
        child = server.proc = process()
        with self.assertRaisesRegex(AssertionError, 'did not wait'):
            with server.observe_exit():
                pass
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with()
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_extended_shutdown_still_fails_and_keeps_diagnostics(self):
        with patch.dict(os.environ, {'LINER_TEST_STOP_TIMEOUT': '30'}):
            evidence = self.shutdown_failure(SimpleNamespace(stdout=' D 344064 00:35'), wait=30)
        self.assertEqual(evidence['ps'], 'D 344064 00:35')
        self.assertEqual(evidence['exit_after_kill'], -9)

    def test_extended_shutdown_can_finish_without_kill(self):
        server = object.__new__(test_board.Server)
        server.proc, server.expected_errors = process(code=0), []
        with patch.dict(os.environ, {'LINER_TEST_STOP_TIMEOUT': '30'}):
            server.close()
        server.proc.wait.assert_called_once_with(timeout=30)
        server.proc.kill.assert_not_called()

    def start_failure(self, child, thread=ImmediateThread):
        with (
            patch.object(test_board.subprocess, 'Popen', return_value=child),
            patch.object(test_board.threading, 'Thread', thread),
            patch.dict(os.environ, {'LINER_TEST_START_TIMEOUT': '5'}),
            self.assertRaises(AssertionError) as failure,
        ):
            test_board.Server('unused-runtime', Path('unused-store'))
        message = failure.exception.args[0]
        self.assertEqual(message[0], 'startup')
        return message[1], dict(zip(message[2::2], message[3::2]))

    def test_exit_status_and_stderr_survive_cleanup(self):
        child = process(stderr='board: corrupt synthetic store\n', code=23)
        lines, evidence = self.start_failure(child)
        self.assertEqual(lines, [''])
        self.assertEqual(
            evidence,
            {
                'exit_before_cleanup': 23,
                'exit_after_cleanup': 23,
                'stderr': 'board: corrupt synthetic store\n',
            },
        )
        child.kill.assert_not_called()
        child.wait.assert_called_once_with()

    def test_posix_signal_status_is_not_replaced_by_cleanup_kill(self):
        child = process(code=-11)
        _, evidence = self.start_failure(child)
        self.assertEqual(evidence['exit_before_cleanup'], -11)
        self.assertEqual(evidence['exit_after_cleanup'], -11)
        child.kill.assert_not_called()

    def test_clean_exit_without_listener_still_fails(self):
        child = process(code=0)
        _, evidence = self.start_failure(child)
        self.assertEqual(evidence['exit_before_cleanup'], 0)
        child.kill.assert_not_called()

    def check_cleanup_kill(self, child, evidence):
        self.assertIsNone(evidence['exit_before_cleanup'])
        self.assertEqual(evidence['exit_after_cleanup'], -9)
        child.kill.assert_called_once_with()

    def test_eof_does_not_claim_child_already_exited(self):
        child = process()
        lines, evidence = self.start_failure(child)
        self.assertEqual(lines, [''])
        self.check_cleanup_kill(child, evidence)

    def test_no_startup_line_preserves_deadline_and_running_state(self):
        child = process()
        with patch.object(WaitingThread, 'join', autospec=True) as joined:
            lines, evidence = self.start_failure(child, WaitingThread)
        self.assertEqual(joined.call_args.args[1], 5)
        self.assertEqual(lines, [])
        self.check_cleanup_kill(child, evidence)

    def test_malformed_startup_line_is_not_accepted(self):
        child = process(stdout='not a listener\n')
        lines, _ = self.start_failure(child)
        self.assertEqual(lines, ['not a listener\n'])
        child.kill.assert_called_once_with()

    def test_invalid_port_reaps_live_child(self):
        child = process(stdout='LISTEN 127.0.0.1 invalid\n')
        with (
            patch.object(test_board.subprocess, 'Popen', return_value=child),
            patch.object(test_board.threading, 'Thread', ImmediateThread),
            self.assertRaises(ValueError),
        ):
            test_board.Server('unused-runtime', Path('unused-store'))
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with()
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_reader_failure_preserves_exited_child_status(self):
        child = process(code=17)
        with (
            patch.object(test_board.subprocess, 'Popen', return_value=child),
            patch.object(test_board.threading, 'Thread', side_effect=RuntimeError('reader')),
            self.assertRaisesRegex(RuntimeError, 'reader'),
        ):
            test_board.Server('unused-runtime', Path('unused-store'))
        child.kill.assert_not_called()
        child.wait.assert_called_once_with()
        self.assertEqual(child.returncode, 17)
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_failed_greeting_closes_unclaimed_socket(self):
        for packets, error in (
            ([b'RTBBS-', b''], AssertionError),
            ([b'unexpected\r\n'], AssertionError),
            ([TimeoutError('greeting')], TimeoutError),
        ):
            sock = Mock()
            sock.recv.side_effect = packets
            with self.subTest(error=error, packets=packets):
                with (
                    patch('test_runtime.socket.create_connection', return_value=sock),
                    self.assertRaises(error),
                ):
                    test_runtime.Client(1234)
                sock.close.assert_called_once_with()

    def test_greeting_leaves_following_line_for_the_caller(self):
        sock = Mock()
        sock.recv.side_effect = [b'RTBBS-', b'PROBE 1\r\nPONG\r\n']
        with patch('test_runtime.socket.create_connection', return_value=sock) as connect:
            client = test_runtime.Client(1234)
        try:
            connect.assert_called_once_with(('127.0.0.1', 1234), timeout=2)
            sock.close.assert_not_called()
            self.assertEqual(client.greeting, b'RTBBS-PROBE 1')
            self.assertEqual(client.line(), b'PONG')
        finally:
            client.close()
        sock.close.assert_called_once_with()

    def shutdown_failure(self, ps_result=None, ps_error=None, wait=5):
        child = process(stderr='synthetic shutdown failure\n')
        timeout = subprocess.TimeoutExpired('unused-runtime', wait)
        child.wait.side_effect = [timeout, -9]
        server = object.__new__(test_board.Server)
        server.proc, server.expected_errors = child, []
        with (
            patch.object(
                test_board.subprocess, 'run', return_value=ps_result, side_effect=ps_error
            ) as snapshot,
            self.assertRaises(AssertionError) as failure,
        ):
            server.close()
        self.assertTrue(child.stdout.closed and child.stderr.closed)
        self.assertIs(failure.exception.__cause__, timeout)
        self.assertEqual(child.wait.call_args_list[0].kwargs, {'timeout': wait})
        child.terminate.assert_called_once_with()
        child.kill.assert_called_once_with()
        snapshot.assert_called_once_with(
            ['ps', '-o', 'stat=,rss=,etime=', '-p', '1234'],
            capture_output=True,
            text=True,
            timeout=2,
            check=False,
        )
        message = failure.exception.args[0]
        self.assertEqual(message[0], f'shutdown exceeded {wait} seconds after terminate')
        return dict(zip(message[1::2], message[2::2]))

    def test_shutdown_timeout_remains_failure_with_process_snapshot(self):
        evidence = self.shutdown_failure(SimpleNamespace(stdout=' S 4096 00:05\n'))
        self.assertEqual(
            evidence,
            {'ps': 'S 4096 00:05', 'exit_after_kill': -9, 'stderr': 'synthetic shutdown failure\n'},
        )

    def test_missing_ps_does_not_hide_shutdown_failure(self):
        evidence = self.shutdown_failure(ps_error=FileNotFoundError('ps'))
        self.assertEqual(evidence['ps'], 'unavailable')
        self.assertEqual(evidence['exit_after_kill'], -9)

    def test_hanging_ps_does_not_hide_shutdown_failure(self):
        evidence = self.shutdown_failure(ps_error=subprocess.TimeoutExpired('ps', 2))
        self.assertEqual(evidence['ps'], 'unavailable')

    def test_invalid_stop_timeout_reaps_a_running_child(self):
        server = object.__new__(test_board.Server)
        child = server.proc = process()
        with (
            patch.dict(os.environ, {'LINER_TEST_STOP_TIMEOUT': 'inf'}),
            self.assertRaisesRegex(ValueError, 'LINER_TEST_STOP_TIMEOUT'),
        ):
            server.close()
        child.terminate.assert_not_called()
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with()
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_interrupted_stop_wait_preserves_error_and_reaps_child(self):
        server = object.__new__(test_board.Server)
        child = server.proc = process()
        error = InterruptedError('wait')
        child.wait.side_effect = [error, -9]
        with self.assertRaises(InterruptedError) as caught:
            server.close()
        self.assertIs(caught.exception, error)
        child.terminate.assert_called_once_with()
        child.kill.assert_called_once_with()
        self.assertEqual(child.wait.call_count, 2)
        child.wait.assert_called_with()
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_crash_shutdown_preserves_exit_status_and_closes_pipes(self):
        server = object.__new__(test_board.Server)
        child = server.proc = process()
        server.expected_errors = []
        server.close(crash=True)
        child.terminate.assert_not_called()
        child.kill.assert_called_once_with()
        child.wait.assert_called_once_with(timeout=5)
        self.assertEqual(child.returncode, -9)
        self.assertTrue(child.stdout.closed and child.stderr.closed)

    def test_explicit_stderr_validator_runs_after_process_wait(self):
        server = exited_server('expected audit\n')

        def validate(errors):
            server.proc.terminate.assert_called_once_with()
            server.proc.wait.assert_called_once_with(timeout=5)
            self.assertEqual(errors, 'expected audit\n')

        check = Mock(side_effect=validate)
        server.close(error_check=check)
        check.assert_called_once_with('expected audit\n')
        self.assertTrue(server.proc.stdout.closed and server.proc.stderr.closed)
        server.proc.kill.assert_not_called()

    def test_stderr_validator_failure_is_not_swallowed(self):
        server = exited_server('wrong audit\n')
        check = Mock(side_effect=AssertionError('audit rejected'))
        with self.assertRaisesRegex(AssertionError, 'audit rejected'):
            server.close(error_check=check)
        server.proc.wait.assert_called_once_with(timeout=5)
        check.assert_called_once_with('wrong audit\n')
        self.assertTrue(server.proc.stdout.closed and server.proc.stderr.closed)

    def test_normal_shutdown_keeps_stderr_assertion(self):
        server = exited_server('unexpected stderr\n')
        with self.assertRaisesRegex(AssertionError, 'unexpected stderr'):
            server.close()
        server.proc.wait.assert_called_once_with(timeout=5)
        server.proc.kill.assert_not_called()


if __name__ == '__main__':
    unittest.main()
