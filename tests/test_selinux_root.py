"""No root/SELinux needed: exercise the privileged source admission boundary."""

from contextlib import ExitStack
import importlib.util
import io
from pathlib import Path
import sys
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, MagicMock, Mock, patch
from unittest.mock import call as expected_call

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('selinux_root', ROOT / 'ci/selinux_root.py')
helper = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(helper)
NATIVE_SPEC = importlib.util.spec_from_file_location(
    'selinux_native', ROOT / 'ci/selinux_native.py'
)
native = importlib.util.module_from_spec(NATIVE_SPEC)
NATIVE_SPEC.loader.exec_module(native)
SHA = 'a' * 40


def archive(entries):
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode='w:gz') as stream:
        for name, kind in entries:
            info = tarfile.TarInfo(name)
            info.type = kind
            if kind == tarfile.REGTYPE:
                info.size = 4
                info.mode = 0o777
                stream.addfile(info, io.BytesIO(b'test'))
            else:
                info.linkname = '/etc/shadow'
                stream.addfile(info)
    return output.getvalue()


class RootBoundaryTests(unittest.TestCase):
    @unittest.skipUnless(native.os.name == 'posix', 'POSIX DAC mode required')
    def test_web_source_is_public_code_under_private_root_umask(self):
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / 'source'
            original = Path(directory) / 'private-checkout'
            package = original / 'webui'
            templates = package / 'templates'
            templates.mkdir(parents=True)
            (package / '__main__.py').write_text('pass\n')
            (templates / 'index.html').write_text('fixture')
            for path in (original, package, templates):
                path.chmod(0o700)
            for path in (package / '__main__.py', templates / 'index.html'):
                path.chmod(0o600)
            previous = native.os.umask(0o077)
            try:
                with patch.object(native, 'ROOT', original):
                    native.stage_web_source(target)
            finally:
                native.os.umask(previous)
            # A separate service uid needs search/read access to code; the
            # surrounding fixture data and root work tree remain private.
            self.assertEqual(target.stat().st_mode & 0o777, 0o755)
            self.assertTrue((target / 'webui' / '__main__.py').is_file())
            for path in (target / 'webui', target / 'webui/templates'):
                self.assertEqual(path.stat().st_mode & 0o777, 0o755)
            for path in (target / 'webui/__main__.py', target / 'webui/templates/index.html'):
                self.assertEqual(path.stat().st_mode & 0o777, 0o644)
            self.assertEqual(package.stat().st_mode & 0o777, 0o700)
            self.assertEqual((package / '__main__.py').stat().st_mode & 0o777, 0o600)
            target.chmod(0o700)
            with self.assertRaises(FileExistsError):
                native.stage_web_source(target)
            self.assertEqual(target.stat().st_mode & 0o777, 0o700)

    def test_only_fixture_avc_denials_leave_private_audit_log(self):
        allowed = 'type=AVC msg=audit(1:1): avc:  denied { read } scontext=system_u:system_r:liner_notes_web_t:s0 tcontext=system_u:object_r:liner_notes_data_t:s0'
        unrelated = allowed.replace('liner_notes_web_t', 'httpd_t')
        argument = 'type=EXECVE msg=audit(1:1): a0="private-argument"'
        path = 'type=PATH msg=audit(1:1): name="private-path"'
        impersonation = 'type=AVC msg=audit(1:1): avc: denied { read } name="liner_notes_web_t" scontext=system_u:system_r:httpd_t:s0'
        permitted = allowed.replace('denied', 'granted')
        self.assertEqual(
            list(
                native.fixture_denials(
                    '\n'.join([allowed, unrelated, argument, path, impersonation, permitted])
                )
            ),
            [allowed],
        )
        self.assertEqual(
            list(native.fixture_denials(allowed + 'x' * 5000)), [(allowed + 'x' * 5000)[:4096]]
        )
        kernel = allowed.replace('type=AVC msg=', 'audit: type=1400 ')
        self.assertEqual(
            list(
                native.fixture_denials(
                    '\n'.join(
                        [
                            kernel,
                            kernel.replace('liner_notes_web_t', 'sshd_t'),
                            kernel.replace('denied', 'granted'),
                            'kernel: unrelated private text',
                        ]
                    )
                )
            ),
            [kernel],
        )

    def test_fixture_uid_is_not_the_ssh_callers_writable_identity(self):
        caller = SimpleNamespace(pw_uid=1002)
        valid = dict(pw_uid=990, pw_gid=990, pw_shell='/sbin/nologin')
        helper.validate_account(SimpleNamespace(**valid), caller, [990], [1002])
        for change, own_groups, caller_groups in (
            ({'pw_uid': 0}, [990], [1002]),
            ({'pw_uid': 1002}, [990], [1002]),
            ({'pw_gid': 0}, [990], [1002]),
            ({'pw_shell': '/bin/bash'}, [990], [1002]),
            ({}, [990, 0], [1002]),
            ({}, [990], [1002, 990]),
        ):
            with self.subTest(change=change), self.assertRaises(ValueError):
                helper.validate_account(
                    SimpleNamespace(**(valid | change)), caller, own_groups, caller_groups
                )

    def test_argument_is_only_exact_sha(self):
        self.assertEqual(helper.validate_sha(SHA), SHA)
        for value in ('main', SHA + ';id', '../source', SHA.upper(), SHA + '\n', ''):
            with self.subTest(value=value), self.assertRaises(ValueError):
                helper.validate_sha(value)

    def test_main_lookup_is_fixed_repository_not_supplied_url(self):
        with patch.object(
            helper, 'get', return_value=b'{"object":{"sha":"' + SHA.encode() + b'"}}'
        ) as get:
            self.assertEqual(helper.current_main(), SHA)
        self.assertEqual(
            get.call_args.args[0],
            'https://api.github.com/repos/matsuotakeshi/liner-notes/git/ref/heads/main',
        )

    def test_rejects_unsafe_archives_before_any_write(self):
        prefix = 'liner-notes-' + SHA
        for entries in (
            [(prefix + '/good', tarfile.REGTYPE), (prefix + '/../escape', tarfile.REGTYPE)],
            [(prefix + '/link', tarfile.SYMTYPE)],
            [(prefix + '/hard', tarfile.LNKTYPE)],
            [(prefix + '/fifo', tarfile.FIFOTYPE)],
            [(prefix + '/file', tarfile.REGTYPE)] * 2,
            [('/absolute', tarfile.REGTYPE)],
            [('other-source/file', tarfile.REGTYPE)],
            [(prefix + '/a\\b', tarfile.REGTYPE)],
        ):
            with tempfile.TemporaryDirectory() as directory:
                target = Path(directory)
                with self.assertRaises(ValueError):
                    helper.extract(archive(entries), target, SHA)
                self.assertEqual(list(target.iterdir()), [])

    def test_valid_source_and_writable_bits_removed(self):
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory)
            helper.extract(
                archive([('liner-notes-' + SHA + '/ci/test', tarfile.REGTYPE)]), target, SHA
            )
            self.assertEqual((target / 'ci/test').read_bytes(), b'test')
            # POSIX chmod semantics are checked on the hosted runner.
            if helper.os.name == 'posix':
                self.assertEqual((target / 'ci/test').stat().st_mode & 0o777, 0o755)


class CoreScenarioTests(unittest.TestCase):
    def test_bootstrap_precedes_link_allowlist_and_connected_checks(self):
        fixture = Mock()
        fixture.start.side_effect = ['boot', 'probe', 'restart']
        args = ['--menu', '--link-accounts', 'members', '2222']
        scenario = SimpleNamespace(core='core', executable='runtime', port=2222, args=list(args))
        with (
            patch.object(native, 'bbs_probe', new=AsyncMock()) as bbs,
            patch.object(native, 'check_connected_services') as services,
        ):
            native.check_core_restarts(fixture, scenario)
        starts = [call.args for call in fixture.start.call_args_list]
        self.assertEqual([a[0] for a in starts], ['core0', 'core1', 'core2'])
        self.assertEqual([a[2] for a in starts], [['--menu', '2222'], args, args])
        self.assertEqual(scenario.args, args)
        self.assertEqual(
            [call.args for call in bbs.await_args_list],
            [(2222, True), (2222, False), (2222, False)],
        )
        services.assert_called_once_with(fixture, scenario)
        self.assertEqual(
            [call.args[0] for call in fixture.stop.call_args_list], ['boot', 'probe', 'restart']
        )

    def test_relocation_keeps_siblings_and_non_path_arguments(self):
        args = ['--menu', '/ci/core/vault/x', '/ci/core-old/x', '/ci/core', '/ci/core/db']
        backup = native.relocated_arguments(args, '/ci/core', '/private/restore')
        recovered = native.relocated_arguments(backup, '/private/restore', '/ci/recovered')
        self.assertEqual(
            recovered,
            ['--menu', '/ci/recovered/vault/x', '/ci/core-old/x', '/ci/core', '/ci/recovered/db'],
        )
        self.assertEqual(args[-1], '/ci/core/db')


class TransferBinaryTests(unittest.TestCase):
    def setUp(self):
        self.fixture = Mock(path=Path('fixture'))
        self.fixture.directory.side_effect = AssertionError('unexpected spool setup')
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.which = stack.enter_context(patch.object(native.shutil, 'which'))
        self.copy = stack.enter_context(patch.object(native.shutil, 'copyfile'))
        self.chmod = stack.enter_context(patch.object(Path, 'chmod', autospec=True))

    def test_missing_sender_or_receiver_stops_before_staging(self):
        for available in ({}, {'lrz': 'rx'}, {'lsz': 'tx'}):
            with self.subTest(available=available):
                self.which.side_effect = available.get
                with self.assertRaisesRegex(ValueError, 'Real lrzsz is required'):
                    native.transfer_fixture(self.fixture, Path('core'), Path('secret'))
                self.copy.assert_not_called()
                self.chmod.assert_not_called()
                self.fixture.label.assert_not_called()
                self.fixture.directory.assert_not_called()

    def test_preferred_and_short_names_use_fixed_destinations(self):
        receiver = self.fixture.path / 'lrz'
        sender = self.fixture.path / 'lsz'
        for rx, tx in (('lrz', 'lsz'), ('lrz', 'sz'), ('rz', 'lsz'), ('rz', 'sz')):
            with self.subTest(rx=rx, tx=tx):
                tools = {name: 'bin/' + name for name in (rx, 'rz', tx, 'sz')}
                self.which.side_effect = tools.get
                self.copy.reset_mock()
                self.chmod.reset_mock()
                self.fixture.label.reset_mock()
                copies = native.stage_transfer_binaries(self.fixture)
                self.assertEqual(copies, [receiver, sender])
                self.assertEqual(
                    self.copy.call_args_list,
                    [expected_call(tools[rx], receiver), expected_call(tools[tx], sender)],
                )
                self.assertEqual(
                    self.chmod.call_args_list, [expected_call(path, 0o755) for path in copies]
                )
                self.assertEqual(
                    self.fixture.label.call_args_list,
                    [expected_call(path, 'bin_t') for path in copies],
                )

    def test_copy_failure_does_not_label_sender_or_start_spooling(self):
        self.which.side_effect = {'lrz': 'rx', 'lsz': 'tx'}.get
        self.copy.side_effect = [None, OSError('copy failed')]
        with self.assertRaisesRegex(OSError, 'copy failed'):
            native.transfer_fixture(self.fixture, Path('core'), Path('secret'))
        self.chmod.assert_called_once_with(self.fixture.path / 'lrz', 0o755)
        self.fixture.label.assert_called_once_with(self.fixture.path / 'lrz', 'bin_t')
        self.fixture.directory.assert_not_called()


class TransferMarkerTests(unittest.TestCase):
    def test_waits_for_new_helper_after_absent_incomplete_and_old_markers(self):
        marker = Mock()
        marker.exists.side_effect = [False, True, True, True, True]
        marker.read_text.side_effect = ['', 'partial', '101', '202']
        with patch.object(native, 'time') as clock:
            self.assertEqual(native.wait_for_transfer_marker(marker, 101), 202)
        self.assertEqual([item.args for item in clock.sleep.call_args_list], [(0.02,)] * 4)

    def test_last_poll_can_succeed(self):
        marker = Mock()
        marker.exists.return_value = True
        marker.read_text.side_effect = ['0'] * 99 + ['101']
        with patch.object(native, 'time') as clock:
            self.assertEqual(native.wait_for_transfer_marker(marker, 0), 101)
        self.assertEqual(clock.sleep.call_count, 99)

    def test_stale_marker_times_out(self):
        marker = Mock()
        marker.exists.return_value = True
        marker.read_text.return_value = '101'
        with patch.object(native, 'time') as clock:
            with self.assertRaisesRegex(AssertionError, 'never reached its denial probe'):
                native.wait_for_transfer_marker(marker, 101)
        self.assertEqual(marker.read_text.call_count, 100)
        self.assertEqual(clock.sleep.call_count, 100)


class MaintenanceProbeTests(unittest.TestCase):
    def setUp(self):
        self.fixture = Mock(path=Path('station'), results=[])
        self.backup = self.fixture.path / 'private'
        self.fixture.directory.return_value = self.backup
        self.core = self.fixture.path / 'stopped'
        self.working = self.backup / 'source'
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(patch.object(native, 'prepare_maintenance_entry', return_value='entry'))
        self.admin = stack.enter_context(patch.object(native, 'admin_command'))
        self.inspect_export = stack.enter_context(patch.object(native, 'admin_probe'))

    def test_verify_failure_prevents_restore_and_relabel(self):
        self.admin.side_effect = [None, None, ValueError('verification failed')]
        with self.assertRaisesRegex(ValueError, 'verification failed'):
            native.maintenance_probe(self.fixture, self.core)
        commands = [call.args[1] for call in self.admin.call_args_list]
        self.assertEqual([args[1] for args in commands], ['fixture-copy', 'db-backup', 'verify'])
        self.assertEqual(commands[0][2:], [self.core, self.working])
        self.assertIn(self.working / 'notes.sqlite', commands[1])
        self.assertEqual(commands[1][-1], commands[2][-1])
        self.inspect_export.assert_not_called()
        self.fixture.label.assert_not_called()
        self.assertFalse(self.fixture.results)

    def test_verified_archive_and_private_export_have_distinct_destinations(self):
        observe = Mock(__name__='observer')
        launch = Mock()
        restored = native.maintenance_probe(self.fixture, self.core, observe=observe, launch=launch)
        self.fixture.directory.assert_called_once_with('backups', 'liner_notes_backup_t')
        calls = self.admin.call_args_list
        commands = [call.args[1] for call in calls]
        self.assertEqual(
            [args[1] for args in commands],
            ['fixture-copy', 'db-backup', 'verify', 'db-restore', 'db-export'],
        )
        for call in calls:
            self.assertIs(call.args[0], self.fixture)
            self.assertEqual(call.args[1][0], 'entry')
            self.assertEqual(call.kwargs, dict(observe=observe, launch=launch, timeout=60))
        copy, backup, verify, restore, export = commands
        archive = self.backup / 'instance.tar.gz'
        exported = self.backup / 'exported'
        self.assertEqual(restored, self.backup / 'restored')
        self.assertEqual(copy[2:], [self.core, self.working])
        for args in (backup, export):
            self.assertEqual(args[args.index('--root') + 1], self.working)
            self.assertEqual(args[args.index('--database') + 1], self.working / 'notes.sqlite')
        self.assertEqual(backup[-1], archive)
        self.assertEqual(verify[2:], [archive])
        self.assertEqual(restore[2:4], [archive, restored])
        self.assertEqual(export[-1], exported)
        self.inspect_export.assert_called_once_with(
            self.fixture, exported / 'vault', observe=observe, launch=launch
        )
        self.fixture.label.assert_called_once_with(restored, 'liner_notes_data_t', True)
        self.assertEqual(len(self.fixture.results), 1)
        self.assertEqual(self.fixture.results[0]['process_observer'], 'observer')

    def test_restore_or_export_failure_stops_before_inspection(self):
        for step in ('db-restore', 'db-export'):
            with self.subTest(step=step):
                self.admin.reset_mock()

                def fail_command(fixture, command, **kwargs):
                    if command[1] == step:
                        raise OSError('command failed')

                self.admin.side_effect = fail_command
                with self.assertRaisesRegex(OSError, 'command failed'):
                    native.maintenance_probe(self.fixture, self.core)
                self.assertEqual(self.admin.call_args.args[1][1], step)
                self.inspect_export.assert_not_called()
                self.fixture.label.assert_not_called()
                self.assertFalse(self.fixture.results)

    def test_failed_inspection_prevents_relabel_and_success(self):
        self.inspect_export.side_effect = ValueError('missing payload')
        with self.assertRaisesRegex(ValueError, 'missing payload'):
            native.maintenance_probe(self.fixture, self.core)
        self.fixture.label.assert_not_called()
        self.assertFalse(self.fixture.results)

    def test_relabel_failure_leaves_only_the_export_result(self):
        def inspected(fixture, vault, **kwargs):
            fixture.results.append({'admin': 'inspected'})

        self.inspect_export.side_effect = inspected
        self.fixture.label.side_effect = PermissionError('relabel failed')
        with self.assertRaisesRegex(PermissionError, 'relabel failed'):
            native.maintenance_probe(self.fixture, self.core)
        self.assertEqual(self.fixture.results, [{'admin': 'inspected'}])


class LinkLifetimeTests(unittest.IsolatedAsyncioTestCase):
    """No sockets, service manager, system accounts or real credentials."""

    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.events = []
        self.store = Mock()
        self.store.close.side_effect = lambda: self.events.append('store')
        self.server = Mock()
        self.server.close.side_effect = lambda: self.events.append('server')
        self.server.wait_closed = AsyncMock(side_effect=lambda: self.events.append('wait'))
        self.bridge = Mock(state={'user': 3})
        self.bridge.open = AsyncMock(return_value=self.bridge)
        self.bridge.command = AsyncMock(return_value={'text': 'Signed incoming body'})
        self.bridge.close = AsyncMock(side_effect=lambda: self.events.append('bridge'))
        self.fixture = Mock(results=[])
        self.fixture.stop.side_effect = lambda unit: self.events.append('service')
        self.fixture.text.return_value = Mock()
        self.fixture.port.side_effect = [1234, 5678]
        self.fixture.account = SimpleNamespace(pw_uid=1, pw_gid=1)
        self.fixture.directory.return_value = MagicMock()
        transport = Mock()
        transport.generate.side_effect = ['local', 'remote']
        transport.certificate_node.return_value = ('id', 'public')
        transport.pull = AsyncMock()
        self.transport = transport
        stack.enter_context(
            patch.dict(
                sys.modules,
                {
                    'cryptography.hazmat.primitives.serialization': Mock(),
                    'webui.bridge': SimpleNamespace(Bridge=Mock(return_value=self.bridge)),
                    'link_transport': transport,
                    'link_store': SimpleNamespace(Store=Mock(return_value=self.store)),
                },
            )
        )
        stack.enter_context(patch.object(native.os, 'chown', create=True))
        self.listen = stack.enter_context(
            patch.object(native.asyncio, 'start_server', return_value=self.server)
        )
        self.store.db.execute.return_value.fetchall.return_value = [
            ('{"event":{"body":"Persisted under Enforcing"}}',)
        ]

    async def exercise(self):
        await native.link_probe(self.fixture, 9999, script_directory=Path('scripts'))

    async def test_rejected_event_closes_store_before_listening(self):
        self.store.accept.side_effect = ValueError('event not accepted')
        with self.assertRaisesRegex(ValueError, 'event not accepted'):
            await self.exercise()
        self.listen.assert_not_called()
        self.assertEqual(self.events, ['store'])

    async def test_peer_not_ready_retries_pull_without_repeating_login(self):
        self.transport.pull.side_effect = [ConnectionRefusedError(), None]
        with patch.object(native.asyncio, 'sleep') as delay:
            await self.exercise()
        delay.assert_awaited_once_with(0.2)
        self.assertEqual(self.transport.pull.await_count, 2)
        self.assertEqual(self.bridge.command.await_count, 3)
        self.assertEqual(self.events, ['service', 'bridge', 'server', 'wait', 'store'])

    async def test_listen_failure_closes_store(self):
        self.listen.side_effect = OSError('listen failed')
        with self.assertRaisesRegex(OSError, 'listen failed'):
            await self.exercise()
        self.assertEqual(self.events, ['store'])
        self.assertFalse(self.fixture.results)

    async def test_bridge_failure_releases_listener_and_store(self):
        self.bridge.open.side_effect = ConnectionError('no bridge')
        with self.assertRaisesRegex(ConnectionError, 'no bridge'):
            await self.exercise()
        self.assertEqual(self.events, ['server', 'wait', 'store'])
        self.assertFalse(self.fixture.results)

    async def test_stop_failure_still_closes_peer(self):
        self.fixture.stop.side_effect = RuntimeError('stop failed')
        with self.assertRaisesRegex(RuntimeError, 'stop failed'):
            await self.exercise()
        self.assertEqual(self.events, ['bridge', 'server', 'wait', 'store'])

    async def test_success_stops_service_before_closing_peer(self):
        await self.exercise()
        self.assertEqual(self.events, ['service', 'bridge', 'server', 'wait', 'store'])
        self.assertEqual(len(self.fixture.results), 1)


if __name__ == '__main__':
    unittest.main()
