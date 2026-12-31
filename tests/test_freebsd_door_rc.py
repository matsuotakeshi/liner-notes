"""Test rc configuration order and Door flags with isolated shell fixtures."""

from contextlib import ExitStack
import os
from pathlib import Path
import shlex
import shutil
import socket
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ('rc.d/liner_notes', 'ports/comms/liner-notes/files/liner_notes.in')
NATIVE_RC_SUBR = Path('/etc/rc.subr')


@unittest.skipUnless(shutil.which('sh'), 'requires a POSIX shell')
class RcConfigTests(unittest.TestCase):
    def test_admin_configuration_wins_in_both_startup_paths(self):
        with tempfile.TemporaryDirectory(prefix='ln-rc-config-') as tmp:
            directory = Path(tmp)
            (directory / 'package.conf').write_text(
                'liner_notes_enable=NO\nliner_notes_bind=127.0.0.1\n'
                'liner_notes_port=2222\nliner_notes_language=en\n'
            )
            (directory / 'rc.conf').write_text(
                'liner_notes_enable=YES\nliner_notes_bind=0.0.0.0\nliner_notes_port=23\n'
            )
            (directory / 'rc.conf.d').mkdir()
            (directory / 'isolated.conf').write_text('liner_notes_port=2023\n')
            # FreeBSD's boot shell has already cached the global configuration.
            # A manual service command uses a fresh shell without that cache.
            if NATIVE_RC_SUBR.is_file():
                # Point the native loader at a private configuration tree.
                # FreeBSD 14 and 15 use different methods to source the files.
                rc_subr = NATIVE_RC_SUBR.read_text()
                service_path_loop = 'for _d in /etc ${local_startup}; do'
                self.assertIn(service_path_loop, rc_subr)
                rc_subr = (
                    rc_subr.replace(service_path_loop, 'for _d in .; do')
                    .replace('/etc/defaults/rc.conf', './defaults.conf')
                    .replace('/etc/rc.conf', './rc.conf')
                )
                (directory / 'defaults.conf').write_text('source_rc_confs() { . ./rc.conf; }\n')
            else:
                rc_subr = '''
load_rc_config() {
    if ! ${_rc_conf_loaded:-false}; then
        . ./rc.conf
        _rc_conf_loaded=true
    fi
    if [ -n "${1:-}" ]; then . "./rc.conf.d/$1"; fi
}
'''
            (directory / 'rc.subr').write_text(
                rc_subr
                + '''
run_rc_command() {
    printf '%s\\n' "$liner_notes_enable" "$liner_notes_bind" "$liner_notes_port" "$liner_notes_language"
}
'''
            )
            env = {
                k: v
                for k, v in os.environ.items()
                if not k.startswith(('liner_notes_', 'LINER_NOTES_RC_CONF', '_rc_conf_loaded'))
            }
            for script in SCRIPTS:
                text = (ROOT / script).read_text().replace('. /etc/rc.subr', '. ./rc.subr')
                for path in ('/usr/local/etc/liner-notes', '%%ETCDIR%%'):
                    text = text.replace(path + '/liner_notes.conf', './package.conf')
                for settings, port in (('', '23'), ('liner_notes_port=2323\n', '2323')):
                    (directory / 'rc.conf.d/liner_notes').write_text(settings)
                    for prefix in ('', '. ./rc.subr; load_rc_config\n'):
                        with self.subTest(script=script, preloaded=bool(prefix), port=port):
                            result = subprocess.run(
                                ['sh', '-s'],
                                input=prefix + text,
                                cwd=directory,
                                env=env,
                                capture_output=True,
                                text=True,
                                timeout=5,
                            )
                            self.assertEqual(result.returncode, 0, result.stderr)
                            self.assertEqual(
                                result.stdout.splitlines(), ['YES', '0.0.0.0', port, 'en']
                            )
                result = subprocess.run(
                    ['sh', '-s'],
                    input=text,
                    cwd=directory,
                    env=env | {'LINER_NOTES_RC_CONF': './isolated.conf'},
                    capture_output=True,
                    text=True,
                    timeout=5,
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.splitlines(), ['NO', '127.0.0.1', '2023', 'ja'])


@unittest.skipUnless(os.name == 'posix', 'requires a POSIX rc shell and Unix socket')
class DoorRcTests(unittest.TestCase):
    def setUp(self):
        fixture = tempfile.TemporaryDirectory(prefix='ln-rc-')
        self.addCleanup(fixture.cleanup)
        self.directory = Path(fixture.name)
        self.daemon = self.directory / 'daemon'
        self.daemon.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$CAPTURE"\n')
        self.daemon.chmod(0o700)
        self.conf = self.directory / 'rc.conf'
        self.conf.touch()

    def start(self, path, value, area='NO', area_socket=''):
        # No service manager or processes outside the fixture are used. Preserve
        # the actual socket preflight and launch argument construction.
        text = (ROOT / path).read_text()
        text = text.replace(
            '. /etc/rc.subr',
            '''check_pidfile() { return 1; }
checkyesno() { [ "$liner_notes_areapc88_enable" = YES ]; }''',
        )
        text = text.replace('exec /usr/sbin/daemon ', 'exec ' + shlex.quote(str(self.daemon)) + ' ')
        text = text.replace(
            'run_rc_command "$1"',
            '''
liner_notes_validate() { liner_notes_validate_isolation; }
liner_notes_ready() { return 0; }
liner_notes_start
''',
        )
        capture = self.directory / 'args'
        capture.unlink(missing_ok=True)
        env = dict(
            os.environ,
            LINER_NOTES_RC_CONF=str(self.conf),
            CAPTURE=str(capture),
            liner_notes_home=str(self.directory),
            liner_notes_door_isolation_socket=value,
            liner_notes_areapc88_enable=area,
            liner_notes_areapc88_isolation_socket=area_socket,
        )
        result = subprocess.run(
            ['/bin/sh', '-s'], input=text, env=env, capture_output=True, text=True, timeout=5
        )
        return result, capture.read_text().splitlines() if capture.exists() else []

    def test_empty_keeps_legacy_launch(self):
        for script in SCRIPTS:
            with self.subTest(script=script):
                result, argv = self.start(script, '')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertNotIn('--door-isolation-socket', argv)
                self.assertNotIn('--areapc88-isolation-socket', argv)

    def test_dedicated_socket_does_not_need_a_live_service(self):
        endpoint = str(self.directory / 'inactive service.sock')
        for script in SCRIPTS:
            with self.subTest(script=script), ExitStack() as cleanup:
                result, argv = self.start(script, '', 'YES', endpoint)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(argv[argv.index('--areapc88-isolation-socket') + 1], endpoint)
                self.assertNotIn('--door-isolation-socket', argv)
                result, argv = self.start(script, endpoint, 'YES', endpoint)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('distinct sockets', result.stderr)
                self.assertFalse(argv)
                with socket.socket(socket.AF_UNIX) as listener:
                    general = str(self.directory / 'general.sock')
                    listener.bind(general)
                    cleanup.callback(Path(general).unlink)
                    result, argv = self.start(script, general, 'YES', endpoint)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(argv[argv.index('--door-isolation-socket') + 1], general)
                    self.assertEqual(argv[argv.index('--areapc88-isolation-socket') + 1], endpoint)

    def test_configured_socket_is_a_single_argument(self):
        endpoint = self.directory / 'control socket.sock'
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(str(endpoint))
            for script in SCRIPTS:
                with self.subTest(script=script):
                    result, argv = self.start(script, str(endpoint))
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(argv.count('--door-isolation-socket'), 1)
                    self.assertEqual(argv[argv.index('--door-isolation-socket') + 1], str(endpoint))

    def test_invalid_setting_is_rejected_before_launch(self):
        regular = self.directory / 'regular'
        regular.touch()
        for script in SCRIPTS:
            for value, reason in (
                ('relative.sock', 'absolute path'),
                ('/' + 'x' * 99, '99 bytes'),
                (str(regular), 'missing or invalid'),
                (str(self.directory / 'missing'), 'missing or invalid'),
            ):
                with self.subTest(script=script, value=value):
                    result, argv = self.start(script, value)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(reason, result.stderr)
                    self.assertFalse(argv)


if __name__ == '__main__':
    unittest.main()
