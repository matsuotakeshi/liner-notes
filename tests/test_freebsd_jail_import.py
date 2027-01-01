"""Import the actual jail entry point with -I, without executing jail operations.

Hosted CI supplies /ci/source as a link to this checkout. No mock modules or
PYTHONPATH entries may make a missing dependency appear to pass this test.
"""

from contextlib import nullcontext
import io
import json
import os
import runpy
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, Mock, call, patch


ROOT = Path(__file__).resolve().parents[1]


class UpgradeStages(unittest.TestCase):
    """Check the actions at package boundaries without starting a service or running pkg."""

    def setUp(self):
        self.entry = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py')

    def test_stop_only_after_start_and_retry_failed_stop(self):
        check = self.entry['_check_services']
        for failure, expected in (
            ('start', ['start']),
            ('status', ['start', 'status', 'stop']),
            ('stop', ['start', 'status', 'uid=', 'stop', 'stop']),
            (None, ['start', 'status', 'uid=', 'stop']),
        ):
            calls = []

            def run(argv, **kwargs):
                action = argv[2]
                calls.append(action)
                if action == failure and calls.count(action) == 1:
                    raise RuntimeError(action)
                return '22'

            with (
                self.subTest(failure=failure),
                patch.dict(check.__globals__, command=run, Path=Mock(), readback=Mock()),
            ):
                account = Mock(pw_uid=22)
                if failure:
                    with self.assertRaisesRegex(RuntimeError, failure):
                        check('cfg', 2222, account, Mock())
                else:
                    check('cfg', 2222, account, Mock())
                self.assertEqual(calls, expected)

    def test_service_readback_requires_worker_identity_and_door_return(self):
        check = self.entry['_check_services']
        account, web_account = Mock(pw_uid=22), Mock(pw_uid=23)
        pid = '/var/run/liner-ci-child.pid'
        rc = '/usr/local/etc/rc.d/liner_notes'
        env = dict(self.entry['ENV'], LINER_NOTES_RC_CONF='cfg')
        start = call.command(['/bin/sh', rc, 'start'], env=env)
        status = call.command(['/bin/sh', rc, 'status'], env=env)
        stop = call.command(['/bin/sh', rc, 'stop'], env=env)
        owner = call.command(['/bin/ps', '-o', 'uid=', '-p', '345'])
        door = call.client.cmd('DOOR 1')
        web = call.web(2222, web_account)
        for failure, error, probes in (
            ('pid', FileNotFoundError, []),
            ('invalid', ValueError, [owner]),
            ('wrong', AssertionError, [owner]),
            ('door', AssertionError, [owner, door]),
            ('web', OSError, [owner, door, web]),
            (None, None, [owner, door, web]),
        ):
            events = Mock()
            uid = {'invalid': '', 'wrong': '0'}.get(failure, '22')
            events.command.return_value = uid
            events.client.cmd.return_value = b'' if failure == 'door' else b'Back to BBS'
            events.web.side_effect = OSError if failure == 'web' else None
            path = Mock()
            if failure == 'pid':
                path.return_value.read_text.side_effect = FileNotFoundError
            else:
                path.return_value.read_text.return_value = '345\n'
            read = Mock(side_effect=lambda port, after: after(events.client))
            with (
                self.subTest(failure=failure),
                patch.dict(
                    check.__globals__,
                    command=events.command,
                    Path=path,
                    readback=read,
                    web_check=events.web,
                ),
            ):
                with self.assertRaises(error) if error else nullcontext():
                    check('cfg', 2222, account, web_account)
                path.assert_called_once_with(pid)
                if door in probes:
                    self.assertEqual(read.call_count, 1)
                    self.assertEqual(read.call_args.args, (2222,))
                else:
                    read.assert_not_called()
                self.assertEqual(events.mock_calls, [start, status, *probes, stop])

    def test_web_readiness_retries_only_io_and_stops_after_failure(self):
        check = self.entry['web_check']
        ready = b'{"name":"Liner notes"}'
        for failures, body, error in (
            (0, ready, None),
            (49, ready, None),
            (50, None, OSError),
            (0, b'not json', json.JSONDecodeError),
            (0, b'{"name":"another service"}', AssertionError),
        ):
            events = Mock()
            replies = [OSError('not ready') for _ in range(failures)]
            response = io.BytesIO(body) if body is not None else None
            if response is not None:
                replies.append(response)
            events.http.request.urlopen.side_effect = replies
            with (
                self.subTest(failures=failures, body=body),
                patch.dict(
                    check.__globals__,
                    command=events.command,
                    free_port=Mock(return_value=8888),
                    os=Mock(),
                    Path=MagicMock(),
                    tempfile=MagicMock(),
                    urllib=events.http,
                    time=events.clock,
                ),
            ):
                if error:
                    with self.assertRaises(error):
                        check(2222, Mock())
                else:
                    check(2222, Mock())
                if response is not None:
                    self.assertTrue(response.closed)
                self.assertEqual(
                    events.http.request.urlopen.call_args_list,
                    [call('http://127.0.0.1:8888/notes/api/messages?lang=en', timeout=1)]
                    * len(replies),
                )
                retries = len(replies) - 1
                self.assertEqual(events.clock.sleep.call_args_list, [call(0.1)] * retries)
                self.assertEqual(
                    [entry.args[0][-1] for entry in events.command.call_args_list],
                    ['start', 'status', 'stop'],
                )
                self.assertEqual(
                    [event[0] for event in events.mock_calls],
                    ['command', 'command', 'http.request.urlopen']
                    + ['clock.sleep', 'http.request.urlopen'] * retries
                    + ['command'],
                )

    def test_restore_verification_uses_a_second_copy_before_returning_rollback_data(self):
        check = self.entry['_verified_backup']
        binary = '/usr/local/bin/runtime'
        data = Path('/var/db/liner-notes')
        restored = Path('/ci/restored')
        tree = Path('/ci/restore-tree')
        copied = tree / 'var/db/liner-notes'
        events = Mock()
        events.restore_command.return_value = ['restore']
        with (
            patch.dict(
                check.__globals__,
                Path=Path,
                PASSWORD='fixture',
                trusted=events.trusted,
                command=events.command,
                restore_command=events.restore_command,
                shutil=events,
                verify_application=events.verify,
            ),
            patch.object(Path, 'mkdir', autospec=True) as mkdir,
        ):
            self.assertEqual(check(binary, data), restored)
        mkdir.assert_called_once_with(copied.parent, parents=True)
        backup, restore, load, copy, verify = events.mock_calls
        self.assertEqual(backup.args[0][2], 'db-backup')
        archive = Path('/ci/pre-update.tar.gz')
        self.assertEqual(backup.args[0][-1], archive)
        self.assertEqual(restore, call.restore_command(archive, restored, '/usr/local/bin'))
        self.assertEqual(load, call.command(['restore']))
        self.assertEqual(copy, call.copytree(restored, copied))
        profile = verify.args[1]
        self.assertEqual(verify, call.verify(tree, profile, events.trusted))
        self.assertEqual(profile['run_user'], 'liner_notes')
        self.assertEqual(profile['executable'], binary)
        self.assertEqual(profile['data_root'], str(data))
        self.assertIs(profile['structured'], True)
        for field, filename in (
            ('database', 'liner.sqlite'),
            ('board', 'notes.dat'),
            ('members', 'members.dat'),
            ('catalog', 'catalog.dat'),
        ):
            self.assertEqual(profile[field], str(data / filename))
        login = profile['probes']['login']['exchanges']
        self.assertEqual(login[1], {'send': 'LOGIN deployprobe\n', 'expect': 'PASSWORD'})
        self.assertEqual(login[-1], {'send': 'fixture\n', 'expect': 'LOGGED IN deployprobe'})
        for name, command, expected in (
            ('article', 'READ 1\n', 'package update article body'),
            ('mail', 'MAIL READ 1\n', 'package update mail body'),
        ):
            exchanges = profile['probes'][name]['exchanges']
            self.assertEqual(exchanges, login + [{'send': command, 'expect': expected}])

    def test_restore_copy_failure_prevents_application_probe(self):
        check = self.entry['_verified_backup']
        verify = Mock()
        files = Mock()
        files.copytree.side_effect = OSError('copy failed')
        with (
            patch.dict(
                check.__globals__,
                Path=Path,
                command=Mock(),
                restore_command=Mock(),
                shutil=files,
                verify_application=verify,
            ),
            patch.object(Path, 'mkdir'),
            self.assertRaisesRegex(OSError, 'copy failed'),
        ):
            check('runtime', Path('/var/db/liner-notes'))
        verify.assert_not_called()

    def test_fresh_install_uses_original_package_after_revision_only_upgrade(self):
        check = self.entry['_check_fresh_install']
        candidate = self.entry['_Candidate'](
            Path('original.pkg'), '0.77', {'version': '0.77_1'}, True, Path('revision.pkg')
        )
        operator = Mock(edits=(), display_overrides=())
        inventory = ['base 1 base/base', 'liner-notes 0.77 comms/liner-notes']
        command = Mock(side_effect=['{}', '\n'.join(inventory)])
        install = Mock(return_value={'fixture': '0700'})
        with patch.dict(
            check.__globals__,
            command=command,
            package_directories=Mock(return_value=set()),
            rollback_samples=Mock(return_value={}),
            fresh_install=install,
            check_payload=Mock(),
        ):
            result = check('pkg', candidate, operator, inventory)
        self.assertEqual(install.call_args.args[:3], ('pkg', Path('original.pkg'), '0.77'))
        self.assertEqual(result, {'fixture': '0700'})


class StationCleanup(unittest.TestCase):
    def test_stop_temporary_bbs_when_client_setup_or_close_fails(self):
        seed = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py')['_seed_station']
        with tempfile.TemporaryDirectory() as temp:
            for failure in ('connect', 'send', 'close', None):
                server = Mock()
                client = Mock()
                connect = Mock(return_value=client)
                send = Mock()
                if failure:
                    action = {'connect': connect, 'send': send, 'close': client.close}[failure]
                    action.side_effect = OSError(failure)
                with (
                    self.subTest(failure=failure),
                    patch.dict(
                        seed.__globals__,
                        Server=Mock(return_value=server),
                        Client=connect,
                        auth=Mock(),
                        post=Mock(),
                        send=send,
                    ),
                ):
                    if failure:
                        with self.assertRaisesRegex(OSError, failure):
                            seed('fixture', Path(temp))
                    else:
                        seed('fixture', Path(temp))
                        send.assert_called_once()
                    server.close.assert_called_once_with()
                    if failure == 'connect':
                        client.close.assert_not_called()
                    else:
                        client.close.assert_called_once_with()


class LinkReadiness(unittest.TestCase):
    """Load the jail's actual service checks and simulate only their I/O."""

    def setUp(self):
        entry = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py')
        self.wait = entry['_wait_for_link']
        self.account = Mock(pw_uid=22)
        self.pidfile = Mock()
        self.pidfile.is_file.return_value = True
        self.control = Mock()
        self.control.is_socket.return_value = True
        self.command = Mock()
        self.clock = Mock()
        overrides = patch.dict(
            self.wait.__globals__,
            LINK_PIDFILE=self.pidfile,
            LINK_CONTROL=self.control,
            command=self.command,
            time=self.clock,
        )
        self.addCleanup(overrides.stop)
        overrides.start()

    def test_waits_for_replacement_supervisor_and_link_child(self):
        self.pidfile.read_text.side_effect = ['', '101\n', '202\n']
        self.command.side_effect = ['{"node":"fixture"}', '12 101 22\n24 202 22\n48 202 33']
        result = self.wait('cfg', self.account, 'fixture', previous='101')
        self.assertEqual(result, ('202', '24'))
        self.assertEqual(self.clock.sleep.call_count, 2)
        self.assertIs(self.command.call_args_list[0].kwargs['user'], self.account)

    def test_stale_supervisor_times_out_without_status_request(self):
        self.pidfile.read_text.return_value = '101'
        with self.assertRaisesRegex(AssertionError, 'did not become ready'):
            self.wait('cfg', self.account, 'fixture', previous='101')
        self.assertEqual(self.clock.sleep.call_count, 100)
        self.command.assert_not_called()

    def test_rejects_wrong_node_and_missing_or_ambiguous_child(self):
        self.pidfile.read_text.return_value = '101'
        self.command.side_effect = ['{"node":"other"}']
        with self.assertRaises(AssertionError):
            self.wait('cfg', self.account, 'fixture')
        for children in ('12 101 33', '12 101 22\n13 101 22'):
            with self.subTest(children=children), self.assertRaises(ValueError):
                self.command.side_effect = ['{"node":"fixture"}', children]
                self.wait('cfg', self.account, 'fixture')


class LinkRestart(unittest.TestCase):
    def setUp(self):
        entry = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py')
        self.restart = entry['_exercise_link_restart']
        self.command = Mock(return_value='supervisor 101')
        self.wait = Mock(side_effect=[('101', '12'), ('101', '12'), ('202', '24')])
        self.status = Mock()
        self.process = Mock()
        self.process.run.return_value = Mock(returncode=1, stderr='already running: 101')
        self.pidfile = Mock()
        self.control = Mock()
        self.pidfile.exists.return_value = self.control.exists.return_value = False
        overrides = patch.dict(
            self.restart.__globals__,
            LINK_PIDFILE=self.pidfile,
            LINK_CONTROL=self.control,
            command=self.command,
            subprocess=self.process,
            _wait_for_link=self.wait,
            _check_link_node=self.status,
        )
        self.addCleanup(overrides.stop)
        overrides.start()

    def test_restart_checks_both_replacement_processes_after_stop(self):
        self.restart('rc', 'cfg', 'user', 'node')
        self.assertEqual(
            self.command.call_args_list,
            [
                call(['rc', 'onestart'], timeout=15),
                call(['rc', 'onestatus']),
                call(['rc', 'onerestart'], timeout=90),
                call(['rc', 'onestop'], timeout=70),
            ],
        )
        self.wait.assert_called_with('cfg', 'user', 'node', previous='101')
        self.assertEqual(
            [item.args[0] for item in self.process.run.call_args_list],
            [['rc', 'onestart'], ['/bin/ps', '-p', '202'], ['/bin/ps', '-p', '24']],
        )
        self.status.assert_called_once_with('cfg', 'user', 'node')

    def test_duplicate_start_cannot_replace_the_child(self):
        self.wait.side_effect = [('101', '12'), ('101', '13')]
        with self.assertRaises(AssertionError):
            self.restart('rc', 'cfg', 'user', 'node')
        self.command.assert_called_with(['rc', 'onestop'], timeout=70)
        self.assertNotIn(call(['rc', 'onerestart'], timeout=90), self.command.call_args_list)
        self.status.assert_not_called()

    def test_duplicate_must_report_existing_supervisor(self):
        self.process.run.return_value.stderr = 'unrelated start error'
        with self.assertRaises(AssertionError):
            self.restart('rc', 'cfg', 'user', 'node')
        self.command.assert_called_with(['rc', 'onestop'], timeout=70)
        self.assertEqual(self.wait.call_count, 1)
        self.status.assert_not_called()

    def test_surviving_child_prevents_offline_probe(self):
        self.process.run.side_effect = [
            Mock(returncode=1, stderr='101'),
            Mock(returncode=1),
            Mock(returncode=0),
        ]
        with self.assertRaises(AssertionError):
            self.restart('rc', 'cfg', 'user', 'node')
        self.status.assert_not_called()

    def test_interrupted_restart_still_stops_the_service(self):
        self.wait.side_effect = [('101', '12'), ('101', '12'), KeyboardInterrupt()]
        with self.assertRaises(KeyboardInterrupt):
            self.restart('rc', 'cfg', 'user', 'node')
        self.command.assert_called_with(['rc', 'onestop'], timeout=70)
        self.status.assert_not_called()

    def test_leftover_control_socket_prevents_offline_probe(self):
        self.control.exists.return_value = True
        with self.assertRaises(AssertionError):
            self.restart('rc', 'cfg', 'user', 'node')
        self.status.assert_not_called()


class IsolatedImport(unittest.TestCase):
    def test_rollback_requires_one_pinned_downgrade(self):
        check = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py')['check_downgrade_plan']
        # Same-version candidates gain a pkg revision in the upgrade fixture.
        installed, previous = '0.77_1', '0.77'
        plan = (
            'The following 1 package(s) will be affected (of 0 checked):\n'
            '\tliner-notes: 0.77_1 -> 0.77\n'
            'Number of packages to be downgraded: 1\n'
        )
        for code in (0, 1):
            check(subprocess.CompletedProcess([], code, plan), installed, previous)
        for code, output in (
            (2, plan),
            (1, ''),
            (1, plan.replace('1 package(s)', '2 package(s)')),
            (1, plan.replace('-> 0.77', '-> 0.770')),
            (1, plan.replace('0.77_1', '0.77')),
        ):
            with self.subTest(code=code, output=output), self.assertRaises(ValueError):
                check(subprocess.CompletedProcess([], code, output), installed, previous)

    def test_real_entrypoint_imports_in_isolated_python(self):
        self.assertEqual(
            Path('/ci/source').resolve(),
            ROOT,
            'Hosted fixture must map /ci/source to this checkout',
        )
        code = """
import json, pathlib, runpy, sys
assert sys.flags.isolated == 1
assert '/ci/source/ci' not in sys.path
entry = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py', run_name='import_check')
helper = sys.modules['freebsd_upgrade_root']
assert pathlib.Path(helper.__file__).resolve() == pathlib.Path('/ci/source/ci/freebsd_upgrade_root.py').resolve()
assert entry['write_door_fixture'] is helper.write_door_fixture
assert entry['PHASE'] == 'admission' and callable(entry['main'])
assert '/ci/source/ci' in sys.path
print(json.dumps({'isolated': True, 'entrypoint_imported': True, 'main_executed': False}))
"""
        with tempfile.TemporaryDirectory() as temporary:
            # Neither a current-directory nor PYTHONPATH module may supply the
            # dependency. -I must import only the explicitly trusted source.
            Path(temporary, 'freebsd_upgrade_root.py').write_text(
                "raise RuntimeError('Untrusted import path used')\n", encoding='utf8'
            )
            environment = dict(os.environ, PYTHONPATH=temporary)
            result = subprocess.run(
                [sys.executable, '-I', '-c', code],
                cwd=temporary,
                env=environment,
                capture_output=True,
                text=True,
                timeout=30,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(
            json.loads(result.stdout),
            {'isolated': True, 'entrypoint_imported': True, 'main_executed': False},
        )


if __name__ == '__main__':
    unittest.main()
