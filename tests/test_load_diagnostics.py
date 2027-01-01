"""Exercise ownership and progress checks without opening sockets or starting the load."""

import hashlib
from pathlib import Path
import unittest
from unittest.mock import Mock, call, patch

import test_stage63_memory as memory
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
