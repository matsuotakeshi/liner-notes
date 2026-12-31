#!/usr/bin/env python3
"""Source checks for the optional Debian AppArmor policy package."""

from pathlib import Path, PurePosixPath
import ast
import importlib.util
import re
import sys
import unittest
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
POLICY = ROOT / 'linux/apparmor'
PROFILES = {
    'liner-notes',
    'liner-notes-web',
    'liner-notes-link',
    'liner-notes-admin',
    'liner-notes-transfer',
    'liner-notes-door-broker',
    'liner-notes-door-launcher',
    'liner-notes-door',
}
PROFILE_HEADER = r'^profile ([a-z-]+)(?: flags=\([^\n]+\))? \{$'
UNITS = {
    'liner-notes',
    'liner-notes-web',
    'liner-notes-link',
    'liner-notes-door-broker',
    'liner-notes-door-isolation',
}


def native_fixture():
    spec = importlib.util.spec_from_file_location('apparmor_root', ROOT / 'ci/apparmor_root.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


class Policy(unittest.TestCase):
    def test_named_only_and_explicit_transitions(self):
        profiles = list((POLICY / 'profiles').iterdir())
        self.assertEqual({path.name for path in profiles}, PROFILES)
        for path in profiles:
            with self.subTest(path=path.name):
                text = path.read_text()
                self.assertEqual(re.findall(PROFILE_HEADER, text, re.M), [path.name])
                self.assertIn(f'include if exists <local/{path.name}>', text)
                rules = '\n'.join(
                    line for line in text.splitlines() if not line.lstrip().startswith('#')
                )
                self.assertNotRegex(rules, r'(?i)\bu[xX]\b|\b[pPcC][iI][xX]\b')
                self.assertNotRegex(
                    rules, r'(?m)^\s*/(?:\*\*|opt/\*\*|var/lib/\*\*|etc/liner-notes/\*\*)\s'
                )
                for target in re.findall(r'-> ([a-z-/&]+),', rules):
                    self.assertTrue(set(target.split('//&')) <= PROFILES)
        self.assertIn(
            'rPx -> liner-notes//&liner-notes-transfer,',
            (POLICY / 'profiles/liner-notes').read_text(),
        )
        self.assertNotIn(
            '//&liner-notes-door,', (POLICY / 'profiles/liner-notes-door-launcher').read_text()
        )
        self.assertIn(
            'mrPx -> liner-notes-door-launcher//&liner-notes-door,',
            (POLICY / 'examples/door-launcher.local').read_text(),
        )

    def test_separate_private_paths(self):
        for role in ('web', 'link', 'door', 'transfer', 'door-broker', 'door-launcher'):
            text = (POLICY / f'profiles/liner-notes-{role}').read_text()
            text = '\n'.join(
                line for line in text.splitlines() if not line.lstrip().startswith('audit deny ')
            )
            self.assertNotIn('/var/lib/liner-notes/{', text)
            self.assertNotIn('/etc/liner-notes/ssh', text)
            if role != 'link':
                self.assertNotIn('/var/lib/liner-notes-link/identity', text)
                self.assertNotIn('link-secrets', text)
        self.assertNotIn('/var/backups/', (POLICY / 'profiles/liner-notes').read_text())

    def test_native_fixture_keeps_project_paths_and_names_private(self):
        helper = native_fixture()
        names = {name: 'ln-aa-ci-dummy-' + name for name in PROFILES}
        sources = [(POLICY / 'profiles' / name).read_text() for name in sorted(PROFILES)]
        result = helper.assemble(sources, names, Path('/tmp/ln-aa-ci-dummy'), '/tmp/probe')
        self.assertEqual(result.count('abi <abi/3.0>,'), 1)
        self.assertEqual(set(re.findall(PROFILE_HEADER, result, re.M)), set(names.values()))
        self.assertIn('/tmp/ln-aa-ci-dummy/var/lib/liner-notes/', result)
        self.assertIn(
            '-> liner-notes//&liner-notes-transfer,', result
        )  # Fixed probe does not exec.
        self.assertNotIn('include if exists <local/', result)
        self.assertNotRegex(
            result, r'(?m)^  (?:audit deny )?/(?:etc|var/lib|var/log|run)/liner-notes'
        )

    def test_native_fetch_has_https_and_time_bounds(self):
        helper = native_fixture()
        url = 'https://raw.githubusercontent.com/matsuotakeshi/liner-notes/example'
        with patch.object(helper, 'run', return_value='bounded') as invoke:
            self.assertEqual(helper.get(url, 16384), 'bounded')
        args = invoke.call_args.args
        self.assertEqual(args[:2], ('/usr/bin/curl', '-q'))
        for flag, value in (
            ('--proto', '=https'),
            ('--connect-timeout', '5'),
            ('--max-time', '15'),
            ('--max-filesize', '16384'),
        ):
            self.assertEqual(args[args.index(flag) + 1], value)
        self.assertEqual(args[-2:], ('--', url))

    def test_native_denial_retries_until_matching_audit_event(self):
        helper = native_fixture()
        event = 'apparmor="DENIED" profile="profile" name="/fixture/data" denied_mask="r"'
        with (
            patch.object(helper, 'probe_run') as probe,
            patch.object(helper.time, 'sleep') as sleep,
            patch.object(helper, 'run', side_effect=[''] * 4 + [event]) as journal,
        ):
            helper.audited_denial('profile', 'unit', '/fixture/probe', 'r', '/fixture/data')
        self.assertEqual(probe.call_count, 2)
        self.assertEqual(journal.call_count, 5)
        self.assertEqual([call.args for call in sleep.call_args_list].count((6,)), 2)

    def _service_policy(self, *, area=False):
        with patch.object(sys, 'path', [str(ROOT), *sys.path]):
            from ci.apparmor_services import policy_text
        paths = sorted((POLICY / 'profiles').iterdir())
        names = {path.name: 'isolated-' + path.name for path in paths}
        root = PurePosixPath('/var/lib/fixture')
        if area:
            names['area-consumer'] = 'isolated-area-consumer'
        return policy_text(paths, names, root, root / 'venv')

    def test_service_policy_retargets_package_paths_and_game_transition(self):
        text = self._service_policy()
        self.assertIn('/var/lib/fixture/usr/sbin/liner-notes mr,', text)
        self.assertIn(
            '/var/lib/fixture/usr/bin/liner-notes-zmodem rPx -> isolated-liner-notes//&isolated-liner-notes-transfer,',
            text,
        )
        self.assertIn(
            '/var/lib/fixture/usr/libexec/liner-notes/doors/example mrPx -> isolated-liner-notes-door-launcher//&isolated-liner-notes-door,',
            text,
        )
        self.assertNotIn('-> liner-notes', text)
        self.assertIn('/var/lib/fixture/usr/share/liner-notes/scripts/ r,', text)
        self.assertIn('flags=(attach_disconnected.path=/.liner-notes-disconnected)', text)
        self.assertIn('/.liner-notes-disconnected/dev/{ptmx,pts/ptmx} rw,', text)
        self.assertIn('/var/lib/fixture/run/liner-notes-door-isolation/control.sock rw,', text)
        self.assertIn(
            'owner link subset /var/lib/fixture/var/lib/liner-notes/vault/[0-9]*.bin -> '
            '/var/lib/fixture/var/lib/liner-notes/vault/[0-9]*.part,',
            text,
        )
        self.assertNotIn('owner link subset /var/lib/liner-notes/', text)
        self.assertIn('/var/lib/fixture/var/lib/liner-notes/{,**} rwk,', text)
        self.assertNotRegex(text, r'(?m)^  /usr/(?:sbin|bin|libexec|share)/liner-notes')

    def test_area_consumer_profile_requires_the_optional_fixture(self):
        ordinary = self._service_policy()
        self.assertNotIn('areapc88', ordinary)
        self.assertNotIn('/run/area/', ordinary)
        self.assertNotIn('profile isolated-area-consumer ', ordinary)

        policy = self._service_policy(area=True)
        marker = 'profile isolated-area-consumer {'
        self.assertEqual(policy.count(marker), 1)
        consumer = policy.split(marker)[1].split('\n}')[0]
        self.assertIn('/var/lib/fixture/usr/bin/areapc88d mr,', consumer)
        self.assertIn('/var/lib/fixture/run/area/{,area.sock} rw,', consumer)
        self.assertIn('/var/lib/fixture/run/liner-notes-door-broker/broker.sock rw,', consumer)
        self.assertIn('network unix stream,', consumer)
        self.assertIn('deny network inet,', consumer)
        self.assertIn('deny network inet6,', consumer)

    def test_opt_in_inactive_package_layout(self):
        self.assertFalse(list((ROOT / 'debian').glob('liner-notes-apparmor.*inst')))
        manifest = (ROOT / 'debian/liner-notes-apparmor.install').read_text()
        self.assertEqual(
            set(manifest.splitlines()), {'etc/apparmor.d/*', 'usr/share/liner-notes-apparmor/*'}
        )
        examples = list((POLICY / 'systemd').glob('*.service.conf'))
        self.assertEqual({p.name.removesuffix('.service.conf') for p in examples}, UNITS)
        for path in examples:
            unit = path.name.removesuffix('.conf')
            name = unit.removesuffix('.service').replace('door-isolation', 'door-launcher')
            text = path.read_text()
            self.assertIn('AssertSecurity=apparmor', text)
            self.assertIn(f'AppArmorProfile={name}\n', text)
            self.assertNotIn('AppArmorProfile=', (ROOT / 'linux' / unit).read_text())
        launcher = (POLICY / 'systemd/liner-notes-door-isolation.service.conf').read_text()
        self.assertIn('RestrictAddressFamilies=\nRestrictAddressFamilies=AF_UNIX', launcher)


class ServiceExercises(unittest.TestCase):
    def setUp(self):
        with patch.object(sys, 'path', [str(ROOT), *sys.path]):
            from ci import apparmor_services
        self.services = apparmor_services

    def test_failed_exercises_preserve_later_results(self):
        fixture = SimpleNamespace(results=[])
        checks = {
            'transfer': Mock(side_effect=TimeoutError('sender')),
            'web-write': Mock(),
            'backup-restore': Mock(side_effect=AssertionError('article')),
        }
        self.services._run_exercises(fixture, checks)
        self.assertEqual(
            fixture.results,
            [
                {'service': 'transfer', 'success': False, 'error': "TimeoutError('sender')"},
                {'service': 'web-write', 'success': True},
                {
                    'service': 'backup-restore',
                    'success': False,
                    'error': "AssertionError('article')",
                },
            ],
        )
        for check in checks.values():
            check.assert_called_once_with()

    def test_door_fixture_routes_only_the_selected_consumer(self):
        root = PurePosixPath('/isolated fixture')
        for area, consumer in ((None, '504'), (root / 'area', '505')):
            fixture = SimpleNamespace(
                bbs=501, broker=502, door=503, consumer=504, game=505, area=area
            )
            with self.subTest(consumer=consumer):
                broker = self.services._door_broker_settings(fixture, root / 'broker.sock')
                self.assertEqual(broker['consumers'], {consumer: [1]})
                self.assertEqual(broker['door_uids'], [503])
                self.assertEqual(broker['broker_uid'], fixture.broker)
                self.assertEqual(broker['socket_gid'], fixture.broker)
                self.assertEqual(broker['bbs_uid'], fixture.bbs)
                self.assertEqual(broker['socket'], '/isolated fixture/broker.sock')
                launch = self.services._door_launch_settings(
                    fixture,
                    endpoint=root / 'control.sock',
                    broker_conf=root / 'broker.json',
                    state=root / 'state',
                    exe=root / 'example',
                    slot=root / 'slot',
                )
                self.assertEqual(launch['bbs_uid'], broker['bbs_uid'])
                self.assertEqual(launch['socket_gid'], fixture.bbs)
                self.assertEqual(launch['socket'], '/isolated fixture/control.sock')
                self.assertEqual(launch['state_dir'], '/isolated fixture/state')
                self.assertEqual(launch['broker_config'], '/isolated fixture/broker.json')
                (entry,) = launch['slots']
                self.assertEqual((entry['uid'], entry['gid']), (503, 503))
                self.assertEqual((entry['door'], entry['node']), (1, 1))
                self.assertEqual(entry['exe'], '/isolated fixture/example')
                self.assertEqual(entry['cwd'], '/isolated fixture/slot')
                self.assertIs(entry['auth'], area is not None)

    def test_door_preparation_failure_is_recorded_without_registering_a_probe(self):
        for area, name in ((None, 'door'), ('fixture', 'area-broker')):
            fixture = SimpleNamespace(area=area, results=[])
            with (
                self.subTest(name=name),
                patch.object(self.services, 'door_setup', side_effect=ValueError('setup failed')),
            ):
                args, checks = self.services._door_exercises(fixture, 2323, ['--telnet'])
                self.assertEqual(args, ['--telnet'])
                self.assertEqual(checks, {})
                self.assertEqual(
                    fixture.results,
                    [{'service': name, 'success': False, 'error': 'setup failed'}],
                )

    def test_only_selected_door_runs_after_preparation(self):
        for area, name in ((None, 'door'), ('fixture', 'area-broker')):
            fixture = SimpleNamespace(area=area, results=[])
            with (
                self.subTest(name=name),
                patch.object(self.services, 'door_setup', return_value=('ipc', 'catalog', 'slot')),
                patch.object(self.services, 'exercise_door') as door,
                patch.object(self.services, 'area_probe') as broker,
            ):
                args, checks = self.services._door_exercises(fixture, 2323, ['--telnet'])
                self.assertEqual(
                    args, ['--doors', 'catalog', '--door-isolation-socket', 'ipc', '--telnet']
                )
                door.assert_not_called()
                broker.assert_not_called()
                self.services._run_exercises(fixture, checks)
                self.assertEqual(fixture.results, [{'service': name, 'success': True}])
                if area:
                    broker.assert_called_once_with(fixture, 2323, self.services.copy)
                    door.assert_not_called()
                else:
                    door.assert_called_once_with(fixture, 2323, 'slot')
                    broker.assert_not_called()

    def test_restore_uses_fresh_paths_and_checks_web_article(self):
        core = PurePosixPath('/private/data')
        restored = core / 'restored'
        fixture = Mock(bbs=417, web_article=53)
        fixture.start.return_value = 'restored-unit'
        with (
            patch.object(self.services, 'maintenance_probe', return_value=restored),
            patch.object(self.services, 'verify_restored') as verify,
        ):
            self.services._verify_backup(fixture, 'live', 'bbs', ['--telnet'], core, 2323)
        fixture.start.assert_called_once_with(
            'restored',
            'bbs',
            [
                '--telnet',
                '--vault-dir',
                '/private/data/restored/vault',
                '--database-structured',
                '/private/data/restored/liner.sqlite',
                '2323',
                '/private/data/restored/notes.dat',
                '/private/data/restored/members.dat',
            ],
            restored,
            '',
            role='liner-notes',
            uid=417,
        )
        fixture.ready.assert_called_once_with(2323)
        verify.assert_awaited_once_with(2323, 53)
        stopped = [call.args for call in fixture.stop.call_args_list]
        self.assertEqual(stopped, [('live',), ('restored-unit',)])


class AreaWorkload(unittest.TestCase):
    def test_only_one_live_door_process_is_accepted(self):
        with patch.object(sys, 'path', [str(ROOT), *sys.path]):
            from ci import apparmor_workloads
        with patch.object(apparmor_workloads, 'Path') as path:
            statuses = []
            path.return_value.glob.return_value = statuses
            for pid, value in enumerate(
                (FileNotFoundError, ProcessLookupError, 'Uid:\t1000\t1000\n', 'Uid:\t100\t100\n'),
                start=1,
            ):
                status = Mock()
                status.parent.name = str(pid)
                if isinstance(value, str):
                    status.read_text.return_value = value
                else:
                    status.read_text.side_effect = value
                statuses.append(status)
            self.assertEqual(apparmor_workloads._area_door_pid(100), 4)
            with self.assertRaises(ValueError):
                apparmor_workloads._area_door_pid(101)
            statuses[2].read_text.return_value = 'Uid:\t100\t100\n'
            with self.assertRaises(ValueError):
                apparmor_workloads._area_door_pid(100)
            statuses[2].read_text.side_effect = PermissionError
            with self.assertRaises(PermissionError):
                apparmor_workloads._area_door_pid(100)


class MaintenanceWorkload(unittest.TestCase):
    def setUp(self):
        with patch.object(sys, 'path', [str(ROOT), *sys.path]):
            from ci.apparmor_workloads import maintenance_probe
        self.probe = maintenance_probe
        tmp = self.enterContext(TemporaryDirectory())
        self.root = Path(tmp) / "site's fixture"
        self.core = self.root / 'var/lib/liner-notes'
        self.backups = self.root / 'var/backups/liner-notes'
        self.backups.mkdir(parents=True)
        self.done = self.backups / 'result'
        self.fixture = Mock(path=self.root, bbs=417)
        self.fixture.layout.return_value = self.backups
        self.fixture.file.return_value = self.root / 'usr/bin/liner-notes-admin'
        self.fixture.start.return_value = 'fixture-unit'
        self.wait = Mock()
        self.enterContext(
            patch.dict(sys.modules, test_door_broker_linux=SimpleNamespace(wait_for=self.wait))
        )

    def test_restore_only_after_verified_result(self):
        self.done.write_text('verified\n')
        restored = self.probe(self.fixture, self.root / 'src', self.core, Mock())
        self.assertEqual(restored, self.core / 'restored')
        self.fixture.start.assert_called_once_with(
            'backup-restore',
            self.fixture.file.return_value,
            [],
            self.core,
            '',
            role='liner-notes-admin',
            uid=417,
            internet=False,
            remain=True,
        )
        ready = self.wait.call_args.args[0]
        self.assertTrue(ready())
        self.done.unlink()
        self.assertFalse(ready())
        self.assertEqual(self.wait.call_args.kwargs, {'seconds': 45})
        self.fixture.stop.assert_called_once_with('fixture-unit')

        name, launcher, mode = self.fixture.file.call_args.args
        self.assertEqual((name, mode), ('usr/bin/liner-notes-admin', 0o755))
        assignments = {
            node.targets[0].id: node.value
            for node in ast.parse(launcher).body
            if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name)
        }
        doctor, backup, verify, restore = ast.literal_eval(assignments['commands'])
        scripts = self.root / 'usr/share/liner-notes/scripts'
        self.assertEqual(doctor[0], str(scripts / 'doctor.py'))
        self.assertIn('--check-database', doctor)
        maintenance = str(scripts / 'maintenance.py')
        archive = str(self.backups / 'fixture.tar.gz')
        self.assertEqual(backup[:2], (maintenance, 'db-backup'))
        self.assertEqual(backup[-1], archive)
        self.assertEqual(verify, (maintenance, 'verify', archive))
        self.assertEqual(restore[:4], (maintenance, 'db-restore', archive, str(restored)))

    def test_timeout_and_partial_result_stop_the_unit(self):
        for failure in (TimeoutError, AssertionError):
            with self.subTest(failure=failure):
                self.fixture.stop.reset_mock()
                self.wait.side_effect = TimeoutError if failure is TimeoutError else None
                self.done.write_text('partial\n')
                with self.assertRaises(failure):
                    self.probe(self.fixture, self.root / 'src', self.core, Mock())
                self.fixture.stop.assert_called_once_with('fixture-unit')


if __name__ == '__main__':
    unittest.main()
