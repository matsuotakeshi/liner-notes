"""Native SSH suite admission/result tests; no private-network connections."""

import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
from native_remote import commands_for, RESULT
from native_ci import all_passed, parse_result
import native_ssh

ROOT = Path(__file__).resolve().parents[1]


class NativeSsh(unittest.TestCase):
    def test_workflow_keeps_main_only_trust_and_shared_host_lock(self):
        import yaml

        doc = yaml.load(
            (ROOT / '.github/workflows/embedded-ssh-native.yml').read_text(), Loader=yaml.BaseLoader
        )
        self.assertEqual(set(doc['on']), {'workflow_dispatch'})
        self.assertEqual(doc['concurrency']['group'], 'liner-notes-native-hosts')
        self.assertEqual(doc['concurrency']['cancel-in-progress'], 'false')
        condition = doc['jobs']['ssh']['if']
        self.assertIn("github.ref == 'refs/heads/main'", condition)
        self.assertIn("github.event_name == 'workflow_dispatch'", condition)
        self.assertIn("github.repository == 'matsuotakeshi/liner-notes'", condition)
        wheels = doc['jobs']['wheels']
        self.assertEqual(wheels['runs-on'], 'ubuntu-24.04')
        self.assertEqual(doc['jobs']['ssh']['needs'], 'wheels')
        selection = """contains(fromJSON('["all","freebsd","solaris"]'), inputs.target)"""
        self.assertIn(selection, wheels['if'])
        self.assertIn("!cancelled()", condition)
        self.assertIn(
            """contains(fromJSON('["success","skipped"]'), needs.wheels.result)""", condition
        )
        self.assertIn(f"({selection} == (needs.wheels.result == 'success'))", condition)
        pip = next(step['run'] for step in wheels['steps'] if 'run' in step)
        for token in (
            '--no-deps',
            '--only-binary=:all:',
            '--require-hashes',
            'ci/native-ssh-wheel-requirements.txt',
        ):
            self.assertIn(token, pip)
        upload = next(
            step for step in wheels['steps'] if step.get('uses') == 'actions/upload-artifact@v4'
        )
        download = next(
            step
            for step in doc['jobs']['ssh']['steps']
            if step.get('uses') == 'actions/download-artifact@v4'
        )
        self.assertEqual(upload['with']['name'], download['with']['name'])
        self.assertEqual(upload['with']['path'], download['with']['path'] + '/*.whl')
        self.assertEqual(set(download['with']), {'name', 'path'})
        command = next(s['run'] for s in doc['jobs']['ssh']['steps'] if 'run' in s)
        self.assertIn('--suite ssh', command)
        self.assertNotIn('${{', command)

    def test_suite_is_distinct_and_does_not_repeat_full_regression(self):
        for target in ('freebsd', 'rocky', 'debian', 'solaris'):
            self.assertEqual(
                commands_for(target, 'ssh'),
                [[sys.executable, 'ci/native_ssh.py', '--target', target]],
            )
            self.assertNotEqual(commands_for(target), commands_for(target, 'ssh'))
        with self.assertRaises(ValueError):
            commands_for('freebsd', 'unknown')

    def test_core_receipt_cannot_attest_encrypted_ssh(self):
        sha = 'a' * 40
        row = dict(source_sha=sha, target='freebsd', status='passed')
        with tempfile.TemporaryDirectory() as temporary:
            log = Path(temporary) / 'worker.log'
            for suite in (None, 'core', 'ssh'):
                record = dict(row, **({'suite': suite} if suite else {}))
                log.write_text(RESULT + json.dumps(record), encoding='utf8')
                self.assertEqual(all_passed([record], ['freebsd'], sha, 'ssh'), suite == 'ssh')
                if suite == 'ssh':
                    parse_result(log, 'freebsd', sha, 'ssh')
                else:
                    with self.assertRaisesRegex(ValueError, 'suite'):
                        parse_result(log, 'freebsd', sha, 'ssh')

    def test_private_solaris_library_is_scoped_and_keeps_system_fallback(self):
        with (
            tempfile.TemporaryDirectory() as temporary,
            patch.object(native_ssh.Path, 'home', return_value=Path(temporary)),
            patch.dict(os.environ, {'PKG_CONFIG_PATH': '/existing'}, clear=True),
        ):
            self.assertIsNone(native_ssh.private_solaris_dependency('solaris'))
            prefix = Path(temporary) / 'liner-notes-deps/libssh-0.12.2/local'
            metadata = prefix / 'lib/pkgconfig/libssh.pc'
            metadata.parent.mkdir(parents=True)
            metadata.write_text('synthetic')
            self.assertIsNone(native_ssh.private_solaris_dependency('debian'))
            self.assertEqual(os.environ['PKG_CONFIG_PATH'], '/existing')
            self.assertEqual(native_ssh.private_solaris_dependency('solaris'), prefix)
            self.assertEqual(
                os.environ['PKG_CONFIG_PATH'], str(metadata.parent) + os.pathsep + '/existing'
            )

    def test_solaris_binary_records_private_library_runpath(self):
        with (
            patch.object(native_ssh.shutil, 'which', return_value='pkg-config'),
            patch.object(native_ssh.subprocess, 'run', return_value=Mock(returncode=0)),
            patch.object(
                native_ssh.subprocess,
                'check_output',
                side_effect=['-I/private/include', '-L/private/lib -lssh'],
            ),
            patch('solaris_ci.build_arguments', return_value=['gmake', 'CFLAGS=-m64']),
            patch.object(native_ssh, 'solaris_stack_runtime', return_value='-lssp -Wl,-R,/gcc/lib'),
        ):
            command = native_ssh.build_command('solaris')
        self.assertIn('CFLAGS=-m64', command)
        self.assertIn(
            'SSH_LIBS=-L/private/lib -lssh -lssp -Wl,-R,/gcc/lib -Wl,-R,/private/lib', command
        )

    def test_solaris_package_does_not_ship_ci_private_library_runpath(self):
        import solaris_ci

        with (
            patch.dict(os.environ, {}, clear=True),
            patch('solaris_ci.configure_build', return_value=['gmake', 'CC=gcc']),
            patch.object(native_ssh, 'private_solaris_dependency', return_value=Path('/private')),
            patch.object(native_ssh.shutil, 'which', return_value='pkg-config'),
            patch.object(native_ssh.subprocess, 'run', return_value=Mock(returncode=0)),
            patch.object(
                native_ssh.subprocess,
                'check_output',
                side_effect=['-I/private/include', '-L/private/lib -lssh'],
            ),
            patch.object(native_ssh, 'solaris_stack_runtime', return_value='-lssp -Wl,-R,/gcc/lib'),
        ):
            command = solaris_ci.configure_native_build(package=True)
            self.assertIn('SSH_CFLAGS=-DLINER_SSH -I/private/include', command)
            self.assertIn('SSH_LIBS=-L/private/lib -lssh -lssp -Wl,-R,/gcc/lib', command)
            self.assertEqual(os.environ['LD_LIBRARY_PATH_64'], str(Path('/private/lib')))

    def test_solaris_stack_protector_runtime_uses_selected_compiler_and_fails_closed(self):
        with tempfile.TemporaryDirectory() as temporary:
            lib = Path(temporary) / 'libssp.so'
            lib.touch()
            with patch.object(
                native_ssh.subprocess, 'check_output', return_value=str(lib)
            ) as query:
                self.assertEqual(
                    native_ssh.solaris_stack_runtime(['gmake', 'CC=gcc']),
                    '-lssp -Wl,-R,' + str(lib.resolve().parent),
                )
                self.assertEqual(
                    query.call_args.args[0], ['gcc', '-m64', '-print-file-name=libssp.so']
                )
            for value in ('libssp.so', str(Path(temporary) / 'missing.so')):
                with patch.object(native_ssh.subprocess, 'check_output', return_value=value):
                    with self.assertRaisesRegex(RuntimeError, 'not disabled'):
                        native_ssh.solaris_stack_runtime(['gmake', 'CC=gcc'])

    def test_native_os_packages_are_read_only_and_pip_stays_in_venv(self):
        for target in ('freebsd', 'solaris', 'debian', 'rocky'):
            with (
                tempfile.TemporaryDirectory() as temporary,
                patch.object(native_ssh, 'ROOT', Path(temporary)),
                patch.object(native_ssh.sys, 'argv', ['native_ssh', '--target', target]),
                patch.object(native_ssh.os, 'geteuid', return_value=100, create=True),
                patch.object(native_ssh.shutil, 'which', return_value='/synthetic/tool'),
                patch.object(native_ssh, 'private_solaris_dependency', return_value=None),
                patch.object(native_ssh, 'build_command', return_value=['make', 'runtime']),
                patch('native_remote.verify_os'),
                patch.object(native_ssh.subprocess, 'run') as run,
            ):
                native_ssh.main()
                commands = [call.args[0] for call in run.call_args_list]
                venv = commands[1]
                self.assertEqual('--system-site-packages' in venv, target in ('freebsd', 'solaris'))
                pip = commands[-3]
                self.assertEqual(pip[0], str(Path(temporary) / '.native-ssh-venv/bin/python'))
                self.assertEqual(pip[1:4], ['-m', 'pip', 'install'])
                self.assertEqual(
                    pip[-2:], ['-r', str(Path(temporary) / 'tests/ssh-requirements.txt')]
                )
                self.assertEqual('--no-index' in pip, target in ('freebsd', 'solaris'))
                self.assertIn('Ed25519', commands[-2][-1])
                self.assertIn('tests/test_ssh_transport.py', commands[-1])

    def test_solaris_wheel_preparation_is_offline_hashed_and_private(self):
        with (
            tempfile.TemporaryDirectory() as temporary,
            patch.object(native_ssh.Path, 'home', return_value=Path(temporary)),
        ):
            manifest = Path(temporary) / 'liner-notes-deps/ssh-client-4.0.0/wheels/requirements.txt'
            manifest.parent.mkdir(parents=True)
            manifest.write_text('fixture')
            for target, count in [('solaris', 4), ('freebsd', 3), ('debian', 2)]:
                with patch.object(native_ssh.subprocess, 'run') as run:
                    native_ssh.install_test_dependencies(target, '/private/venv/bin/python')
                self.assertEqual(run.call_count, count)
                commands = [c.args[0] for c in run.call_args_list]
                self.assertTrue(all(c[0] == '/private/venv/bin/python' for c in commands))
                if target == 'solaris':
                    for flag in ('--require-hashes', '--no-index', '--no-deps'):
                        self.assertIn(flag, commands[0])
                    self.assertEqual(commands[0][-1], str(manifest))
                if target in ('freebsd', 'solaris'):
                    overlay = commands[-3]
                    for flag in (
                        '--require-hashes',
                        '--no-deps',
                        '--only-binary=:all:',
                        '--force-reinstall',
                    ):
                        self.assertIn(flag, overlay)
                    self.assertEqual(overlay[overlay.index('--find-links') + 1], str(ROOT.parent))
                    self.assertEqual(
                        overlay[-1], str(ROOT / 'ci/native-ssh-wheel-requirements.txt')
                    )
                    self.assertTrue(all('--no-index' in command for command in commands[:-1]))
                self.assertIn('Ed25519', commands[-1][-1])
                self.assertTrue(all(c.kwargs['check'] for c in run.call_args_list))

    def test_controller_transfers_only_locked_pure_wheels(self):
        from native_ci import copy_offline_ssh_wheels

        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'ci').mkdir()
            dest = root / 'build/native-ssh-wheels'
            dest.mkdir(parents=True)
            wheel = {}
            lock = root / 'ci/native-ssh-wheel-requirements.txt'
            versions = {'paramiko': '5.1.0', 'invoke': '3.0.3'}
            lines = []
            for name, version in versions.items():
                data = (name + ' fixture').encode()
                lines.append(f"{name}=={version} --hash=sha256:{hashlib.sha256(data).hexdigest()}")
                wheel[name] = dest / f"{name}-{version}-py3-none-any.whl"
                wheel[name].write_bytes(data)
            lock.write_text("\n".join(lines), encoding="ascii")
            with patch('native_ci.ROOT', root), patch('native_ci.run_setup') as setup:

                def copy():
                    copy_offline_ssh_wheels('guest', 'key', '/run/private', None, None)

                copy()
                setup.assert_called_once()
                command = setup.call_args.args[0]
                self.assertEqual(command[0], 'scp')
                self.assertIn('StrictHostKeyChecking=yes', command)
                self.assertEqual(
                    command[-3:], [wheel['invoke'], wheel['paramiko'], 'guest:/run/private/']
                )
                setup.reset_mock()
                extra = dest / 'unlisted.whl'
                extra.touch()
                with self.assertRaisesRegex(ValueError, 'exactly two'):
                    copy()
                extra.unlink()
                wheel['invoke'].write_bytes(b'wrong bytes')
                with self.assertRaisesRegex(ValueError, 'hash mismatch'):
                    copy()
                wheel['invoke'].unlink()
                with self.assertRaisesRegex(ValueError, 'exactly two'):
                    copy()
                lock.write_text(lines[0], encoding='ascii')
                with self.assertRaisesRegex(ValueError, 'Incomplete'):
                    copy()
                setup.assert_not_called()

    def test_missing_libssh_fails_without_installing_or_skipping(self):
        for executable, code in ((None, 0), ('pkg-config', 1)):
            with (
                patch.object(native_ssh.shutil, 'which', return_value=executable),
                patch.object(
                    native_ssh.subprocess, 'run', return_value=Mock(returncode=code)
                ) as call,
            ):
                with self.assertRaisesRegex(RuntimeError, 'libssh'):
                    native_ssh.build_command('rocky')
                if executable:
                    self.assertEqual(
                        call.call_args.args[0], ['pkg-config', '--atleast-version=0.10', 'libssh']
                    )
                else:
                    call.assert_not_called()

    def test_default_runtime_and_ports_include_ssh_with_explicit_opt_out(self):
        make = (ROOT / 'Makefile').read_text().splitlines()
        self.assertIn('SSH_CFLAGS?=-DLINER_SSH', make)
        self.assertIn('SSH_LIBS?=-lssh', make)
        ports = (ROOT / 'ports/comms/liner-notes/Makefile').read_text()
        defaults = next(line for line in ports.splitlines() if line.startswith('OPTIONS_DEFAULT='))
        self.assertIn('SSH', defaults.split())
        self.assertIn('SSH_MAKE_ARGS_OFF=\tSSH_CFLAGS= SSH_LIBS=', ports)
        package = (ROOT / 'ci/build-freebsd-package.sh').read_text()
        for platform in ('freebsd15', 'freebsd14-i386'):
            line = next(line for line in package.splitlines() if platform + ')' in line)
            self.assertIn('SSH', line.split('options="')[1].split('"')[0].split())
        hosted = (ROOT / 'ci/linux.sh').read_text()
        self.assertNotIn('SSH_CFLAGS=', hosted)
        self.assertNotIn('SSH_LIBS=', hosted)
        self.assertIn('tests/test_ssh_transport.py ./runtime', hosted)

    def test_native_build_uses_libssh_flags_and_keeps_listener_opt_in(self):
        with (
            patch.object(native_ssh.shutil, 'which', return_value='pkg-config'),
            patch.object(native_ssh.subprocess, 'run', return_value=Mock(returncode=0)),
            patch.object(
                native_ssh.subprocess,
                'check_output',
                side_effect=['-I/fixture/include\n', '-L/fixture/lib -lssh\n'],
            ),
        ):
            command = native_ssh.build_command('freebsd')
        self.assertIn('SSH_CFLAGS=-DLINER_SSH -I/fixture/include', command)
        self.assertIn('SSH_LIBS=-L/fixture/lib -lssh', command)
        self.assertNotIn('check', command)


if __name__ == '__main__':
    unittest.main()
