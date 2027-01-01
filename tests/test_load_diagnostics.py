"""Exercise ownership and progress checks without opening sockets or starting the load."""

import hashlib
from pathlib import Path
import unittest
from unittest.mock import Mock, call, patch

import test_stage63_memory as memory
import test_stage64_members as members
import test_stage70_scale as structured
import test_stage71_load as mixed


class MemoryClients(unittest.TestCase):
    def test_failed_setup_and_shutdown_still_close_every_resource_in_order(self):
        for loaded in (False, True):
            for stage in ('first', 'second', 'login', 'close'):
                with self.subTest(loaded=loaded, stage=stage):
                    self.exercise(loaded, stage)

    def exercise(self, loaded, stage):
        trace = Mock()
        peers = [trace.alice, trace.bob]
        count = {'first': 0, 'second': 1}.get(stage, 2)
        clients = [*peers[:count], OSError(stage)]
        if stage == 'close':
            trace.alice.close.side_effect = OSError(stage)
        with (
            patch.object(memory, 'Server', return_value=trace.server),
            patch.object(memory, 'Client', side_effect=clients),
            patch.object(memory, 'auth', side_effect=OSError('login')),
            self.assertRaisesRegex(OSError, stage) as error,
        ):
            if loaded:
                memory.check_loaded_store('runtime', Path('.'), 1)
            else:
                memory.measure_baseline('runtime', Path('.'))
        if stage == 'close':
            self.assertEqual(str(error.exception.__context__), 'login')
        self.assertEqual(
            trace.mock_calls, [call.alice.close(), call.bob.close()][:count] + [call.server.close()]
        )


class ScaleClients(unittest.TestCase):
    def test_first_connection_failure_closes_server(self):
        station = Path('.')
        for suite, action, args in (
            (members, members.prepare_maximum_accounts, ('runtime', 'generator', station)),
            (members, members.check_last_member, ('runtime', station, 0)),
            (members, members.check_preserved_post, ('runtime', station)),
            (structured, structured.measure_baseline, ('runtime', station, [])),
            (structured, structured.check_loaded_data, ('runtime', station, [], 0)),
            (structured, structured.check_restart, ('runtime', station, [])),
        ):
            with (
                self.subTest(action=action.__name__),
                patch.object(suite, 'Server') as server,
                patch.object(suite, 'Client', side_effect=ConnectionError('connect')),
            ):
                with self.assertRaisesRegex(ConnectionError, 'connect'):
                    action(*args)
                server.return_value.close.assert_called_once_with()

    def test_second_member_and_replacement_connections(self):
        for stage in ('second', 'replace', 'admin close'):
            with self.subTest(stage=stage):
                trace = Mock()
                failing = ConnectionError(stage)
                clients = [trace.admin, failing]
                expected = [call.admin.close(), call.server.close()]
                if stage != 'second':
                    clients = [trace.admin, trace.member, failing]
                    expected.insert(0, call.member.close())
                if stage == 'admin close':
                    clients[-1] = trace.replacement
                    trace.admin.close.side_effect = failing
                    expected.insert(2, call.replacement.close())
                with (
                    patch.object(members, 'Server', return_value=trace.server),
                    patch.object(members, 'Client', side_effect=clients),
                    patch.object(members, 'auth'),
                    patch.object(members, 'rss', return_value=1),
                    patch.object(members, 'check_board_and_retirement'),
                    patch.object(members, 'cmd', side_effect=[b'PASSWORD', b'ERR authentication']),
                    self.assertRaises(ConnectionError) as error,
                ):
                    members.check_last_member('runtime', Path('.'), 0)
                self.assertIs(error.exception, failing)
                self.assertEqual(trace.mock_calls, expected)

    def test_structured_handoff_closes_each_client_once(self):
        for loaded in (False, True):
            for stage in ('first close', 'replacement', 'second login'):
                with self.subTest(loaded=loaded, stage=stage):
                    self.check_handoff(loaded, stage)

    def check_handoff(self, loaded, stage):
        trace = Mock()
        failing = ConnectionError(stage)
        if stage == 'first close':
            trace.alice.close.side_effect = failing
        second = failing if stage == 'replacement' else trace.bob
        with (
            patch.object(structured, 'Server', return_value=trace.server),
            patch.object(structured, 'Client', side_effect=[trace.alice, second]),
            patch.object(structured, 'auth', side_effect=[failing] if loaded else [None, failing]),
            patch.object(structured, 'check_loaded_articles', return_value=1),
            self.assertRaises(ConnectionError) as error,
        ):
            if loaded:
                structured.check_loaded_data('runtime', Path('.'), [], 0)
            else:
                structured.measure_baseline('runtime', Path('.'), [])
        self.assertIs(error.exception, failing)
        expected = [call.alice.close(), call.server.close()]
        if stage == 'second login':
            expected.insert(1, call.bob.close())
        self.assertEqual(trace.mock_calls, expected)


class MixedLoad(unittest.TestCase):
    def test_admission_releases_each_connection_once_on_close_failure(self):
        server = Mock()
        clients = [Mock() for _ in range(128)]
        clients[1].close.side_effect = OSError('close')
        with (
            patch.object(mixed, 'prepare_vault', return_value=('vault', [])),
            patch.object(mixed, 'start_load_server', return_value=server),
            patch.object(mixed, 'Client', side_effect=clients),
            patch.object(mixed, 'cmd', return_value=b'PONG') as cmd,
            patch.object(mixed, 'open_mixed_clients') as start,
            self.assertRaisesRegex(OSError, 'close'),
        ):
            mixed.run('runtime', 'vaultctl', 600, 'structured')
        cmd.assert_called_once_with(clients[-1], 'PING')
        start.assert_not_called()
        for client in clients:
            client.close.assert_called_once_with()
        server.close.assert_called_once_with()

    def test_sampling_error_signals_stop_before_pool_shutdown(self):
        workers = mixed._MixedWorkers(Mock(), [])
        pool = Mock()
        pool.submit.return_value.done.return_value = False
        stopped = []
        with (
            patch.object(mixed.concurrent.futures, 'ThreadPoolExecutor') as executor,
            patch.object(mixed, 'rss', side_effect=[42, OSError('sample')]),
        ):
            executor.return_value.__enter__.return_value = pool
            executor.return_value.__exit__.side_effect = lambda *args: stopped.append(
                workers.stop.is_set()
            )
            with self.assertRaisesRegex(OSError, 'sample'):
                workers.measure(600, 'blocks')
        self.assertEqual(stopped, [True])
        self.assertEqual(
            pool.submit.call_args_list,
            [call(workers._writer, i) for i in range(24)]
            + [call(workers._transfer, i) for i in range(24, 32)],
        )

    def test_transfer_close_failure_signals_other_workers(self):
        for stage in ('registration', 'connector'):
            with self.subTest(stage=stage):
                registration, connector = Mock(), Mock()
                failed = registration if stage == 'registration' else connector
                failed.close.side_effect = OSError(stage)
                workers = mixed._MixedWorkers(Mock(), [registration])
                workers.deadline = 0
                with patch.object(mixed, 'LineConnector', return_value=connector) as start:
                    workers._transfer(0)
                self.assertTrue(workers.stop.is_set())
                self.assertEqual(workers.failures, [repr(OSError(stage))])
                registration.close.assert_called_once_with()
                if stage == 'registration':
                    start.assert_not_called()
                else:
                    connector.close.assert_called_once_with()

    def test_download_requires_progress_and_the_exact_announced_length(self):
        digest = hashlib.sha256(b'abc').hexdigest()
        for parts in ([b'a', b'bc'], [b'', b'abc'], [b'ab', b'c!']):
            with self.subTest(parts=parts):
                client = Mock()
                client.begin_download.return_value = (3, digest)
                client.read_download.side_effect = parts
                count = Mock()
                if parts[0] == b'a':
                    mixed.verify_download(client, 9, digest, count)
                    self.assertEqual(client.read_download.call_args_list, [call(9, 0), call(9, 1)])
                    client.complete_download.assert_called_once_with(9)
                    count.assert_called_once_with('downloads')
                else:
                    with self.assertRaisesRegex(AssertionError, 'download chunk'):
                        mixed.verify_download(client, 9, digest, count)
                    client.complete_download.assert_not_called()
                    count.assert_not_called()


if __name__ == '__main__':
    unittest.main()
