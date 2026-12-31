#!/usr/bin/env python3
"""Source checks for the optional Debian AppArmor policy package."""

from pathlib import Path, PurePosixPath
import importlib.util
import re
import sys
import unittest
from unittest.mock import patch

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


if __name__ == '__main__':
    unittest.main()
