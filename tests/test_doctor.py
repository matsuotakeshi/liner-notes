"""Read-only diagnostics: fixtures, corruption, live WAL and secret isolation."""

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import sqlite3
import stat
import subprocess
import sys
import tempfile
import unittest
import datetime
from contextlib import closing
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
target_parser = argparse.ArgumentParser(add_help=False)
target_parser.add_argument('--doctor-module', type=Path, default=ROOT / 'scripts/doctor.py')
target_args, unittest_args = target_parser.parse_known_args()
sys.argv[1:] = unittest_args
DOCTOR = target_args.doctor_module.resolve(strict=True)
spec = importlib.util.spec_from_file_location('doctor', DOCTOR)
doctor = importlib.util.module_from_spec(spec)
spec.loader.exec_module(doctor)


class CapabilitiesTests(unittest.TestCase):
    def test_capabilities_distinguish_live_probes_and_staging_without_opening_data(self):
        for system, executable, listener in [
            ('Linux', '/proc/PID/exe', '/proc/PID/net/tcp + fd'),
            ('FreeBSD', 'procstat -b', 'sockstat -4'),
            ('SunOS', 'unsupported', 'unsupported'),
        ]:
            args = [sys.executable, '-B', str(DOCTOR), '--capabilities', '--json', '--os', system]
            data = json.loads(subprocess.check_output(args))
            self.assertFalse(data['inspected'])
            self.assertEqual((data['executable'], data['tcp4_listener']), (executable, listener))
            self.assertEqual(data['solaris_door_lock'], system == 'SunOS')
            self.assertEqual('selinux' in data['checks'], system == 'Linux')
            with tempfile.TemporaryDirectory() as folder:
                missing = Path(folder) / 'not-created'
                data = json.loads(subprocess.check_output([*args, '--root', str(missing)]))
                self.assertFalse(missing.exists())
                self.assertNotIn('selinux', data['checks'])
                self.assertEqual(
                    (data['tcp4_listener'], data['executable']), ('not-live', 'not-live')
                )
        for option in ('--check-all', '--require-selinux', '--check-database'):
            self.assertEqual(subprocess.run([*args, option], capture_output=True).returncode, 2)
        self.assertEqual(doctor.capabilities('OpenBSD', False)['checks'], [])


class DoctorTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='doctor-fixture-')
        self.root = Path(self.tmp.name)
        self.write(
            '/etc/liner-notes/liner-notes.env',
            'LINER_NOTES_OPTIONS="--database /var/lib/liner-notes/liner.sqlite 2222"\n',
        )
        uid = os.getuid() if hasattr(os, 'getuid') else 0
        gid = os.getgid() if hasattr(os, 'getgid') else 0
        self.write(
            '/etc/passwd',
            '\n'.join(
                f'{name}:x:{uid}:{gid}::/:/bin/false'
                for name in ('liner_notes', 'liner_notes_web', 'liner_notes_link')
            )
            + '\n',
        )
        self.write('/usr/sbin/liner-notes', '#!/bin/sh\nexit 99\n', 0o755)
        self.database()

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name, data, mode=0o600):
        p = self.root / name.lstrip('/')
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data.encode() if isinstance(data, str) else data)
        p.chmod(mode)
        return p

    def database(self):
        p = self.root / 'var/lib/liner-notes/liner.sqlite'
        p.parent.mkdir(parents=True, exist_ok=True)
        with closing(sqlite3.connect(p)) as db:
            db.executescript(
                'CREATE TABLE storage_meta(id INTEGER PRIMARY KEY,version INTEGER); INSERT INTO storage_meta VALUES(1,3); CREATE TABLE streams(id INTEGER,name TEXT,length INTEGER,revision INTEGER); CREATE TABLE blocks(stream INTEGER,number INTEGER,value BLOB);'
            )
            db.commit()
        return p

    def instance(self, *args):
        return doctor.Doctor(
            doctor.parser().parse_args(['--root', str(self.root), '--os', 'Linux', *args])
        )

    def state(self):
        return {
            str(p.relative_to(self.root)): (
                hashlib.sha256(p.read_bytes()).hexdigest(),
                p.stat().st_mode,
                p.stat().st_mtime_ns,
            )
            for p in self.root.rglob('*')
            if p.is_file()
        }

    def test_clean_database_and_no_source_mutation(self):
        before = self.state()
        report = self.instance('--check-database').run()
        self.assertEqual(report['exit_code'], 0, report)
        self.assertEqual(before, self.state())
        self.assertNotIn('link_service', sys.modules)

    def test_wal_commit_is_seen_without_touching_source(self):
        p = self.root / 'var/lib/liner-notes/liner.sqlite'
        db = sqlite3.connect(p)
        try:
            db.execute('PRAGMA journal_mode=WAL')
            db.execute('UPDATE storage_meta SET version=99')
            db.commit()
            before = self.state()
            result = self.instance('--check-database').run()
            self.assertEqual(result['exit_code'], 2, result)
            self.assertEqual(before, self.state())
        finally:
            db.close()

    def test_corruption_missing_and_wrong_schema(self):
        p = self.root / 'var/lib/liner-notes/liner.sqlite'
        for data in (b'not a SQLite database', b''):
            p.write_bytes(data)
            self.assertEqual(self.instance('--check-database').run()['exit_code'], 2)
        p.unlink()
        self.assertEqual(self.instance('--check-database').run()['exit_code'], 2)

    def test_journal_and_resource_limits_are_inconclusive(self):
        self.write('/var/lib/liner-notes/liner.sqlite-journal', b'active transaction')
        report = self.instance('--check-database').run()
        self.assertEqual(report['exit_code'], 1)
        self.assertIn('busy', [r['code'] for r in report['results']])
        (self.root / 'var/lib/liner-notes/liner.sqlite-journal').unlink()
        self.assertEqual(
            self.instance('--check-database', '--max-database-bytes', '1').run()['exit_code'], 1
        )

    def test_concurrent_source_change_is_not_corruption(self):
        original = doctor.sqlite3.connect

        def changing(*args, **kwargs):
            path = self.root / 'var/lib/liner-notes/liner.sqlite'
            os.utime(path, ns=(path.stat().st_atime_ns, path.stat().st_mtime_ns + 1000000000))
            return original(*args, **kwargs)

        with patch.object(doctor.sqlite3, 'connect', changing):
            report = self.instance('--check-database').run()
        self.assertEqual(report['exit_code'], 1)
        self.assertEqual(report['results'][-1]['code'], 'busy')

    def test_no_shell_network_or_configured_executable_execution(self):
        marker = 'SECRET-do-not-print'
        self.write(
            '/etc/liner-notes/liner-notes.env', f'LINER_NOTES_OPTIONS="$(touch /tmp/{marker})"\n'
        )
        with (
            patch.object(doctor.subprocess, 'run', side_effect=AssertionError('execution')),
            patch('socket.socket.connect', side_effect=AssertionError('network')),
        ):
            report = self.instance('--check-all').run()
        self.assertNotIn(marker, json.dumps(report))
        self.assertEqual(report['exit_code'], 2)

    def test_optional_features_not_configured(self):
        report = self.instance('--check-links', '--check-doors', '--check-transfers').run()
        self.assertEqual(report['exit_code'], 0, report)
        self.assertEqual([r['code'] for r in report['results']], ['disabled'] * 3)

    def test_explicitly_enabled_features_require_configuration(self):
        for feature in ('doors', 'transfers'):
            report = self.instance('--check-' + feature, '--enable', feature).run()
            self.assertEqual(report['exit_code'], 2, report)
            self.assertEqual(report['results'][-1]['code'], 'missing')

    def test_invalid_core_options_are_rejected_without_echo(self):
        for text in (
            '--unknown SECRET 23',
            '--lang SECRET 23',
            '--bind hostname 23',
            '70000',
            '--database --menu 23',
            '--max-mail -1 23',
            '--id-digits 12 23',
            '--idle-seconds 86401 23',
        ):
            self.write('/etc/liner-notes/liner-notes.env', f'LINER_NOTES_OPTIONS="{text}"\n')
            report = self.instance('--check-doors').run()
            self.assertEqual(report['exit_code'], 2, text)
            self.assertNotIn('SECRET', json.dumps(report))

    def test_ssh_options(self):
        opts = doctor.options('--ssh-port 2223 --ssh-host-key /private/key --ssh-attempts 6 2222')
        self.assertEqual(opts['ssh-port'], '2223')
        for text in (
            '--ssh-port 2223 2222',
            '--ssh-port 65536 2222',
            '--ssh-timeout 0 2222',
            '--ssh-attempts 21 2222',
            '--ssh-bind hostname 2222',
        ):
            with self.assertRaises(ValueError):
                doctor.options(text)

    def test_connection_option_boundaries_and_first_failure(self):
        valid = (
            '--ssh-port 65535 --ssh-host-key "/test/key file" --ssh-attempts 20 '
            '--ssh-timeout 300 --ui-default erika-k --ui-allow rtbbs,erika-k '
            '--max-mail 2147483646 1 "board file" members catalog'
        )
        opts = doctor.options(valid)
        self.assertEqual(opts['ssh-host-key'], '/test/key file')
        self.assertEqual(opts['ui-default'], 'erika-k')
        self.assertEqual(opts['port'], 1)
        self.assertEqual(opts['board'], 'board file')
        self.assertEqual(doctor.options('--ssh-port 0 65535')['port'], 65535)
        for text, reason in (
            ('--ssh-port 1 --ui-allow rtbbs,rtbbs 23', 'UI default/allowlist'),
            ('--ui-default mmm --ui-allow rtbbs 23', 'UI default/allowlist'),
            ('--ssh-attempts ０１ --ssh-port 22 23', 'SSH number'),
            ('--ssh-port 22 --id-digits 0 23', 'SSH host key required'),
            ('--max-mail 2147483647 --ssh-timeout 301 23', 'number'),
            ('--ui-policy invalid --max-mail x 23', 'enum'),
        ):
            with self.subTest(text=text):
                with self.assertRaises(ValueError) as error:
                    doctor.options(text)
                self.assertEqual(str(error.exception), reason)

    def test_report_controls_and_limit_are_applied_to_both_fields(self):
        obj = self.instance()
        obj.add('config', 'ok', location='a\n\t\x7fb', detail='項' * 2047 + '\x00end')
        self.assertEqual(obj.results[-1]['location'], 'a???b')
        self.assertEqual(obj.results[-1]['detail'], '項' * 2047 + '?')

    def test_database_flag_order_and_explicit_override(self):
        parsed = doctor.options('--database-structured /old.sqlite --database /actual.sqlite 2222')
        self.assertEqual(parsed['database'], '/actual.sqlite')
        self.assertNotIn('database-structured', parsed)
        self.write(
            '/etc/liner-notes/liner-notes.env',
            'LINER_NOTES_OPTIONS="--database-structured /old.sqlite 2222"\n',
        )
        obj = self.instance('--check-database', '--database', '/actual.sqlite')
        obj.load()
        self.assertEqual(obj.core['database'], '/actual.sqlite')
        self.assertNotIn('database-structured', obj.core)

    def test_binary_version_is_read_without_execution(self):
        self.write(
            '/usr/sbin/liner-notes',
            b'\x7fELF\x00Liner notes 0.69 (stage69)\r\n\x00Liner notes 0.74.1\r\n\x00',
            0o755,
        )
        obj = self.instance('--check-config')
        obj.load()
        obj.check_config()
        self.assertTrue(
            any(r['detail'].startswith('embedded version=0.74.1; sha256=') for r in obj.results),
            obj.results,
        )

    def test_freebsd_rc_overrides_config(self):
        self.write(
            '/usr/local/etc/liner-notes/liner_notes.conf',
            'liner_notes_port="2222"\nliner_notes_database="/var/lib/liner-notes/liner.sqlite"\n',
        )
        self.write(
            '/etc/rc.conf', 'liner_notes_port="23"\nliner_notes_program="/opt/notes/runtime"\n'
        )
        obj = self.instance('--os', 'FreeBSD', '--check-database')
        obj.load()
        self.assertEqual(obj.core['port'], 23)
        self.assertEqual(obj.program, '/opt/notes/runtime')

    def test_doors_validate_slots_duplicates_and_drop_without_launch(self):
        self.write('/games/run', b'ELF-fixture', 0o755)
        self.write('/etc/liner-notes/doors.conf', '1|0|600|/games/run|/games|Example|dorinfo1:2\n')
        before = self.state()
        obj = self.instance('--check-doors', '--doors-config', '/etc/liner-notes/doors.conf')
        # Windows has no executable mode bits; native CI exercises real UNIX access.
        if os.name == 'nt':
            with patch.object(obj, 'access', return_value=True):
                report = obj.run()
        else:
            report = obj.run()
        self.assertEqual(report['exit_code'], 1, obj.results)
        self.assertEqual(before, self.state())
        for text in (
            '1|0|600|/games/run|/games|Example|dorinfo1:33\n',
            '1|0|600|/games/run|/games|Example\n1|0|600|/games/run|/games|Duplicate\n',
            '1|6|600|/games/run|/games|Example\n',
        ):
            self.write('/etc/liner-notes/doors.conf', text)
            self.assertEqual(
                self.instance(
                    '--check-doors', '--doors-config', '/etc/liner-notes/doors.conf'
                ).run()['exit_code'],
                2,
            )

    def test_doors_dedicated_route_does_not_treat_policy_placeholders_as_paths(self):
        config = '/etc/liner-notes/doors.conf'
        lobby = '26|0|3600|-|-|AREA-PC88 - Multiplayer Lobby|none:2|route=areapc88\n'
        self.write(config, lobby)
        report = self.instance('--check-doors', '--doors-config', config).run()
        self.assertEqual(report['exit_code'], 1)
        for row in (lobby.replace('route=areapc88', 'route=unknown'), lobby + '0' + lobby):
            self.write(config, row)
            report = self.instance('--check-doors', '--doors-config', config).run()
            self.assertEqual(report['exit_code'], 2)

    @unittest.skipUnless(os.name == 'posix', 'Native helper ownership/modes')
    def test_solaris_door_helper_readonly_trust_and_fallback(self):
        self.solaris_door_helper_scenario()

    @unittest.skipUnless(os.name == 'posix', 'Native helper ownership/modes')
    def test_solaris_door_helper_with_group_writable_umask(self):
        previous = os.umask(0o002)
        try:
            self.solaris_door_helper_scenario()
        finally:
            os.umask(previous)

    def solaris_door_helper_scenario(self):
        self.write('/opt/liner-notes/sbin/liner-notes', b'ELF-fixture', 0o755)
        helper = self.write(
            '/opt/liner-notes/libexec/liner-notes-door-lock', b'helper never executed', 0o755
        )
        # A valid installation has trusted ancestors independently of the
        # invoking shell's umask. Ubuntu CI uses 0002 (mkdir defaults to 0775).
        for name in ('opt', 'opt/liner-notes', 'opt/liner-notes/sbin', 'opt/liner-notes/libexec'):
            (self.root / name).chmod(0o700)
        self.write('/etc/liner-notes/doors.conf', '# no enabled games yet\n')
        self.write(
            '/etc/liner-notes/solaris.json',
            json.dumps(
                dict(
                    program='/opt/liner-notes/sbin/liner-notes',
                    working_directory='/var/opt/liner-notes',
                    arguments=['--doors', '/etc/liner-notes/doors.conf', '2222'],
                )
            ),
        )

        def report():
            before = self.state()
            with patch.object(
                subprocess, 'run', side_effect=AssertionError('No helper or host command')
            ):
                result = self.instance('--os', 'SunOS', '--check-doors').run()
            self.assertEqual(before, self.state())
            return result

        result = report()
        self.assertEqual(result['exit_code'], 0, result)
        sibling = self.write('/opt/liner-notes/sbin/liner-notes-door-lock', b'unsafe', 0o777)
        self.assertEqual(report()['exit_code'], 0)  # unsafe first candidate, valid fallback
        parked_helper = helper.rename(helper.with_suffix('.disabled'))
        self.assertEqual(report()['exit_code'], 2)
        sibling.unlink()
        self.assertEqual(report()['exit_code'], 2)
        parked_helper.rename(helper)
        # FreeBSD can inherit /tmp's group, which need not belong to the test user.
        os.chown(helper, -1, os.getegid())
        for mode in (0o777, 0o4755, 0o2755, 0o644):
            helper.chmod(mode)
            self.assertEqual(stat.S_IMODE(helper.stat().st_mode), mode)
            self.assertEqual(report()['exit_code'], 2)
        helper.chmod(0o755)
        for mode in (0o775, 0o777):
            helper.parent.chmod(mode)
            self.assertEqual(report()['exit_code'], 2)
        helper.parent.chmod(0o755)
        self.assertEqual(report()['exit_code'], 0)
        # Optional Doors disabled: no helper is needed or diagnosed.
        helper.unlink()
        self.write(
            '/etc/liner-notes/solaris.json',
            json.dumps(
                dict(
                    program='/opt/liner-notes/sbin/liner-notes',
                    working_directory='/var/opt/liner-notes',
                    arguments=['2222'],
                )
            ),
        )
        self.assertEqual(report()['exit_code'], 0)

    def test_link_syntax_and_secret_not_echoed(self):
        self.write(
            '/etc/liner-notes/link.toml',
            '[node]\nidentity="SECRET-do-not-print"\n[bbs]\npassword_file="PRIVATE"\n',
        )
        report = self.instance('--check-links', '--link-config', '/etc/liner-notes/link.toml').run()
        self.assertEqual(report['exit_code'], 2)
        self.assertNotIn('SECRET-do-not-print', json.dumps(report))
        self.assertNotIn('PRIVATE', json.dumps(report))

    def test_cli_json_language_and_exit_codes(self):
        for lang in ('ja', 'en'):
            p = subprocess.run(
                [
                    sys.executable,
                    '-B',
                    str(DOCTOR),
                    '--root',
                    str(self.root),
                    '--os',
                    'Linux',
                    '--check-database',
                    '--json',
                    '--lang',
                    lang,
                ],
                capture_output=True,
                encoding='utf-8',
                env=dict(os.environ, PYTHONIOENCODING='utf-8'),
            )
            self.assertEqual(p.returncode, 0, p.stderr)
            report = json.loads(p.stdout)
            self.assertTrue(report['read_only'])
            self.assertEqual(report['results'][-1]['message'], doctor.TEXT['ok'][lang == 'en'])

    def test_staged_root_escape_rejected(self):
        obj = self.instance('--check-database')
        with self.assertRaises(ValueError):
            obj.path('/../../outside')

    def test_staged_supplementary_groups(self):
        self.write('/etc/passwd', 'liner_notes_web:x:1201:1201::/:/bin/false\n')
        self.write(
            '/etc/group',
            'liner_notes_web:x:1201:\nliner_notes_linkctl:x:1301:someone,liner_notes_web\n',
        )
        self.assertEqual(
            self.instance('--check-permissions').account('liner_notes_web'), (1201, {1201, 1301})
        )

    def test_replaced_regular_file_not_read(self):
        path = self.write('/target', 'original')
        original = doctor.os.open

        def replacing(filename, flags, *args, **kwargs):
            if Path(filename) == path:
                path.unlink()
                path.write_text('PRIVATE-REPLACEMENT', encoding='ascii')
            return original(filename, flags, *args, **kwargs)

        with patch.object(doctor.os, 'open', replacing):
            with self.assertRaises(doctor.InspectionChanged):
                self.instance('--check-config').read('/target')

    @unittest.skipIf(
        os.name == 'nt', 'UNIX no-follow/nonblocking race test runs in hosted/native CI'
    )
    def test_fifo_and_symlink_swap_never_read_or_block(self):
        original = doctor.os.open
        for kind in ('fifo', 'symlink'):
            path = self.write('/target-' + kind, 'original')
            secret = self.write('/secret-' + kind, 'PRIVATE')
            flags_seen = []

            def replacing(filename, flags, *args, **kwargs):
                if Path(filename) == path:
                    flags_seen.append(flags)
                    path.unlink()
                    if kind == 'fifo':
                        os.mkfifo(path)
                    else:
                        path.symlink_to(secret)
                return original(filename, flags, *args, **kwargs)

            with patch.object(doctor.os, 'open', replacing):
                with self.assertRaises((ValueError, OSError)):
                    self.instance('--check-config').read('/target-' + kind)
            self.assertTrue(flags_seen[0] & os.O_NONBLOCK)
            self.assertTrue(flags_seen[0] & os.O_NOFOLLOW)
            self.assertEqual(secret.read_text(), 'PRIVATE')

    @unittest.skipIf(
        os.name == 'nt', 'UNIX nonblocking database race test runs in hosted/native CI'
    )
    def test_database_swap_to_fifo_is_inconclusive_not_a_read(self):
        path = self.root / 'var/lib/liner-notes/liner.sqlite'
        original = doctor.os.open

        def replacing(filename, flags, *args, **kwargs):
            if Path(filename) == path:
                path.unlink()
                os.mkfifo(path)
            return original(filename, flags, *args, **kwargs)

        with patch.object(doctor.os, 'open', replacing):
            report = self.instance('--check-database').run()
        self.assertEqual(report['exit_code'], 1, report)
        self.assertEqual(report['results'][-1]['code'], 'busy')

    def test_quota_validation_matches_zero_and_duplicate_rules(self):
        for text, code in [
            ('members=999999\nbody_bytes=262144\n', 0),
            ('members=0\n', 2),
            ('body_bytes=262145\n', 2),
            ('members=10\nmembers=20\n', 2),
            ('unknown=1\n', 2),
        ]:
            self.write('/etc/liner-notes/limits.conf', text)
            obj = self.instance('--check-config')
            obj.check_limits('/etc/liner-notes/limits.conf')
            self.assertEqual(any(r['status'] == 'error' for r in obj.results), code == 2)

    def test_solaris_json_is_not_evaluated(self):
        self.write(
            '/etc/liner-notes/solaris.json',
            json.dumps(
                dict(
                    program='/opt/liner-notes/sbin/liner-notes',
                    working_directory='/var/opt/liner-notes',
                    arguments=['--database', '/var/lib/liner-notes/liner.sqlite', '2222'],
                )
            ),
        )
        obj = self.instance('--os', 'SunOS', '--check-database')
        self.assertEqual(obj.run()['exit_code'], 0, obj.results)
        self.assertEqual(obj.data_dir, '/var/opt/liner-notes')

    def test_systemd_program_is_not_silently_adopted(self):
        obj = self.instance('--check-config')
        obj.command = lambda name, args: (
            (0, 'MainPID=0\nActiveState=inactive\nExecStart={ path=/different/program ; }\n')
            if name == 'systemctl'
            else None
        )
        obj.load()
        self.assertEqual(obj.program, '/usr/sbin/liner-notes')
        obj.check_config()
        self.assertTrue(any(r['code'] == 'mismatch' for r in obj.results))

    def test_database_symlink_never_opened(self):
        if os.name == 'nt':
            self.skipTest('UNIX symlink privilege test runs in hosted/native CI')
        p = self.root / 'var/lib/liner-notes/liner.sqlite'
        source = p.with_name('original.sqlite')
        p.rename(source)
        p.symlink_to(source)
        self.assertEqual(self.instance('--check-database').run()['exit_code'], 2)

    def test_missing_web_templates_are_not_reported_as_bbs_failure(self):
        self.write(
            '/etc/liner-notes/web/web.toml',
            '[web]\norigin="https://example.test"\nbase_path="/notes/"\ntemplates="/missing/templates"\n[bbs]\nport=2222\nhost="127.0.0.1"\n',
        )
        obj = self.instance('--check-config', '--web-config', '/etc/liner-notes/web/web.toml')
        obj.check_web()
        self.assertTrue(
            any(
                r['code'] == 'missing' and r['location'] == '/missing/templates'
                for r in obj.results
            ),
            obj.results,
        )

    def test_invalid_template_has_its_own_diagnostic(self):
        self.write(
            '/etc/liner-notes/web/web.toml',
            '[web]\norigin="https://example.test"\ntemplates="/templates"\n[bbs]\nport=2222\n',
        )
        self.write('/templates/index.html', b'\xff')
        self.write('/templates/components.html', '<div></div>')
        obj = self.instance('--check-config', '--web-config', '/etc/liner-notes/web/web.toml')
        obj.check_web()
        self.assertTrue(
            any(
                r['code'] == 'syntax' and r['location'] == '/templates/index.html'
                for r in obj.results
            ),
            obj.results,
        )

    @unittest.skipIf(
        os.name == 'nt', 'POSIX private-file permissions are verified by hosted/native CI'
    )
    def test_resume_receipt_valid_then_receiver_changed(self):
        receiver = self.write('/usr/bin/lrz', b'not executed', 0o755)
        self.write('/usr/bin/lsz', b'not executed', 0o755)
        self.write('/usr/bin/helper', b'not executed', 0o755)
        spool = self.root / 'var/lib/liner-notes/spool'
        spool.mkdir(mode=0o700)
        self.write(
            '/var/lib/liner-notes/lrz-resume.json',
            json.dumps(
                dict(
                    patch='crc32-lp64-v1', sha256=hashlib.sha256(receiver.read_bytes()).hexdigest()
                )
            ),
        )
        obj = self.instance('--check-transfers')
        obj.core['zmodem-helper'] = '/usr/bin/helper'
        before = self.state()
        obj.check_transfers()
        self.assertFalse(any(r['code'] == 'resume' for r in obj.results), obj.results)
        self.assertEqual(before, self.state())
        receiver.write_bytes(b'upgraded binary')
        obj.results = []
        obj.check_transfers()
        self.assertTrue(any(r['code'] == 'resume' for r in obj.results))
        obj.results = []
        obj.access = lambda path, user, bits: path.name != 'lrz-resume.json'
        obj.check_transfers()
        self.assertTrue(
            any(
                r['code'] == 'permission' and r['location'].endswith('lrz-resume.json')
                for r in obj.results
            )
        )

    @unittest.skipIf(
        os.name == 'nt', 'POSIX private-file permissions are verified by hosted/native CI'
    )
    def test_private_file_and_ancestor_access(self):
        p = self.write('/private/secret', 'SECRET', 0o644)
        obj = self.instance('--check-permissions')
        self.assertFalse(obj.item('permissions', '/private/secret', private=True))
        p.chmod(0o600)
        self.assertTrue(obj.item('permissions', '/private/secret', private=True))
        # A foreign account may not traverse a 0700 parent even if leaf is 0644.
        p.chmod(0o644)
        p.parent.chmod(0o700)
        obj.account = lambda name: (123456, {123456})
        self.assertFalse(obj.access(p, 'other', 4))

    def _check_link_key_mismatch(self, cfg, board):
        obj = self.instance('--check-links')
        before = self.state()
        obj.check_link_certificates(cfg, {board: 1})
        self.assertFalse(any(r['status'] == 'error' for r in obj.results), obj.results)
        self.assertEqual(before, self.state())
        key = self.root / 'identity/identity.key'
        key.write_bytes((self.root / 'peer/identity.key').read_bytes())
        obj.results = []
        obj.check_link_certificates(cfg, {board: 1})
        self.assertTrue(any(r['code'] == 'certificate' for r in obj.results))

    def _write_link_fixture(self, board):
        (self.root / 'identity').chmod(0o700)
        self.write('/etc/liner-notes/link-accounts.conf', '1 17\n')
        self.write('/link/bbs-password', 'SYNTHETIC-SECRET\n')
        (self.root / 'link').chmod(0o700)
        with closing(sqlite3.connect(self.root / 'link/link.sqlite')) as db:
            db.executescript(
                'CREATE TABLE events(seq INTEGER); CREATE TABLE cursors(peer TEXT,sequence INTEGER);'
            )
            db.commit()
        (self.root / 'link/link.sqlite').chmod(0o600)
        self.write(
            '/etc/liner-notes/link.toml',
            f'''[node]
identity="/identity"
database="/link/link.sqlite"
port=9044
[bbs]
host="127.0.0.1"
port=2222
login="linkfixture"
password_file="/link/bbs-password"
[[boards]]
id="{board}"
local=1
[[peers]]
host="example.invalid"
certificate="/peer/identity.crt"
boards=["{board}"]
''',
        )

    def _check_link_write_permissions(self, obj):
        database = self.root / 'link/link.sqlite'
        database.chmod(0o400)
        obj.results = []
        obj.check_links()
        self.assertTrue(
            any(
                r['code'] == 'permission' and r['location'] == '/link/link.sqlite'
                for r in obj.results
            )
        )
        database.chmod(0o600)
        config = self.root / 'etc/liner-notes/link.toml'
        config.write_text(
            config.read_text().replace('[node]\n', '[node]\nrotate_tls=true\n'),
            encoding='utf-8',
        )
        (self.root / 'identity').chmod(0o500)
        obj.results = []
        obj.check_links()
        self.assertTrue(
            any(r['code'] == 'permission' and r['location'] == '/identity' for r in obj.results)
        )
        (self.root / 'identity').chmod(0o700)

    @unittest.skipIf(
        os.name == 'nt', 'POSIX secret protection required; full certificate tests run in hosted CI'
    )
    def test_link_identity_certificates_and_mismatch(self):
        try:
            from cryptography import x509
            from cryptography.hazmat.primitives import serialization
            from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
            from cryptography.x509.oid import NameOID
        except ImportError:
            self.skipTest(
                'optional cryptography unavailable; required in dedicated hosted doctor CI'
            )

        def generate(directory, expired=False):
            key = Ed25519PrivateKey.generate()
            name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'doctor fixture')])
            now = datetime.datetime.now(datetime.timezone.utc)
            cert = (
                x509.CertificateBuilder()
                .subject_name(name)
                .issuer_name(name)
                .public_key(key.public_key())
                .serial_number(1)
                .not_valid_before(now - datetime.timedelta(days=3))
                .not_valid_after(now + datetime.timedelta(days=-1 if expired else 3))
                .sign(key, None)
            )
            self.write(
                directory + '/identity.key',
                key.private_bytes(
                    serialization.Encoding.PEM,
                    serialization.PrivateFormat.PKCS8,
                    serialization.NoEncryption(),
                ),
            )
            self.write(directory + '/identity.crt', cert.public_bytes(serialization.Encoding.PEM))

        generate('/identity')
        generate('/peer')
        board = 'a' * 64
        cfg = dict(
            node=dict(identity='/identity'),
            peers=[
                dict(
                    certificate='/peer/identity.crt',
                    host='example.invalid',
                    port=9044,
                    boards=[board],
                )
            ],
        )
        self._check_link_key_mismatch(cfg, board)
        generate('/identity')
        generate('/peer')
        self._write_link_fixture(board)
        obj = self.instance('--check-links', '--link-config', '/etc/liner-notes/link.toml')
        obj.load()
        obj.core['link-accounts'] = '/etc/liner-notes/link-accounts.conf'
        before = self.state()
        with patch('socket.socket.connect', side_effect=AssertionError('network')):
            obj.check_links()
        self.assertFalse(any(r['status'] == 'error' for r in obj.results), obj.results)
        self.assertNotIn('SYNTHETIC-SECRET', json.dumps(obj.results))
        self.assertEqual(before, self.state())
        if os.getuid() != 0:
            self._check_link_write_permissions(obj)
        generate('/identity')
        generate('/peer', expired=True)
        obj.results = []
        obj.check_link_certificates(cfg, {board: 1})
        self.assertTrue(any(r['code'] == 'certificate' for r in obj.results))

    def test_selinux_not_applicable_and_strict_requirement(self):
        obj = self.instance('--check-selinux', '--os', 'FreeBSD')
        obj.check_selinux()
        self.assertEqual(obj.results[-1]['code'], 'disabled')
        obj = self.instance('--check-selinux', '--require-selinux')
        obj.check_selinux()
        self.assertEqual(obj.results[-1]['status'], 'error')

    def test_selinux_policy_missing_and_unconfined_distinct(self):
        obj = self.instance('--check-selinux')
        obj.pid = {'core': 42}
        self.write('/proc/42/attr/current', 'system_u:system_r:unconfined_service_t:s0')

        def query(name, args):
            if name == 'getenforce':
                return 0, 'Enforcing\n'
            if name == 'semodule':
                return 0, 'other_policy 1.0\n'
            if name == 'ls':
                return 0, 'system_u:object_r:default_t:s0 /file\n'
            return None

        obj.command = query
        obj.check_selinux()
        self.assertTrue(
            any(r['code'] == 'unconfined' and r['status'] == 'warning' for r in obj.results),
            obj.results,
        )
        self.assertFalse(any(r['status'] == 'error' for r in obj.results), obj.results)
        self.assertTrue(
            any(r['detail'] == 'liner_notes policy module missing' for r in obj.results)
        )
        obj.results = []
        obj.args.require_selinux = True
        obj.check_selinux()
        self.assertTrue(
            any(r['code'] == 'unconfined' and r['status'] == 'error' for r in obj.results)
        )
        obj.results = []
        obj.args.require_selinux = False
        obj.command = lambda name, args: (
            (0, 'liner_notes 0.1.0\n') if name == 'semodule' else query(name, args)
        )
        obj.check_selinux()
        self.assertTrue(
            any(r['code'] == 'unconfined' and r['status'] == 'error' for r in obj.results)
        )


if __name__ == '__main__':
    unittest.main()
