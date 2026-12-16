"""Portable backend contracts plus own-process native peer/reaper checks."""

import ctypes
import errno
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import door_processes as dp
from door_broker import peer_uid
import door_broker


class Backend(unittest.TestCase):
    def test_linux_procfs_uses_explicit_buffering_and_rechecks_uid(self):
        # Default buffering probes whether the process status file is a TTY.
        # Exercise the real file and keep the pidfd release/error checks.
        original = Path.open

        def checked(path, *args, **kw):
            if path.name == 'status':
                self.assertGreater(kw.get('buffering', -1), 1)
            return original(path, *args, **kw)

        with tempfile.TemporaryDirectory() as name:
            entry = Path(name) / '123'
            entry.mkdir()
            status = entry / 'status'
            with (
                patch.object(dp.sys, 'platform', 'linux'),
                patch.object(dp.Path, 'open', checked),
                patch.object(dp.Path, 'iterdir', return_value=[entry]),
                patch.object(dp.os, 'pidfd_open', return_value=9876, create=True),
                patch.object(dp.os, 'close') as close,
            ):
                for state, expected in [('S', True), ('Z', False)]:
                    with original(status, 'w') as out:
                        out.write('Uid:\t5\t5\t65004\t5\nState:\t' + state + '\n')
                    self.assertEqual(dp.processes(65004, sig=9), expected)
                    self.assertFalse(dp.processes(65005, sig=9))
                with patch.object(dp.Path, 'open', side_effect=PermissionError):
                    with self.assertRaises(PermissionError):
                        dp.processes(65004, sig=9)
                self.assertEqual(close.call_count, 5)
                close.assert_called_with(9876)

    def test_linux_pidfd_einval_requires_confirmed_disappearance(self):
        with tempfile.TemporaryDirectory() as directory:
            entry = Path(directory) / '123'
            entry.mkdir()
            with (
                patch.object(dp.sys, 'platform', 'linux'),
                patch.object(dp.Path, 'iterdir', return_value=iter([entry])),
                patch.object(
                    dp.os, 'pidfd_open', side_effect=OSError(errno.EINVAL, 'gone'), create=True
                ),
                patch.object(dp.os, 'close') as close,
            ):
                self.assertFalse(dp.processes(65004, sig=9))
                close.assert_not_called()
            (entry / 'status').write_text('Uid:\t65004\t65004\t65004\t65004\nState:\tS\n')
            with (
                patch.object(dp.sys, 'platform', 'linux'),
                patch.object(dp.Path, 'iterdir', return_value=iter([entry])),
                patch.object(
                    dp.os, 'pidfd_open', side_effect=OSError(errno.EINVAL, 'present'), create=True
                ),
            ):
                with self.assertRaises(OSError) as error:
                    dp.processes(65004, terminate=True, sig=9)
                self.assertEqual(error.exception.errno, errno.EINVAL)

    def test_linux_pidfd_errors_and_unverifiable_status_fail_closed(self):
        from unittest.mock import Mock

        entry = Mock()
        entry.name = '123'
        entry.__truediv__ = Mock(return_value=Mock())
        for number in (errno.EACCES, errno.EPERM, errno.EMFILE, errno.EINVAL):
            status = entry.__truediv__.return_value
            status.stat.side_effect = PermissionError(errno.EACCES, 'cannot verify')
            with (
                self.subTest(number=number),
                patch.object(dp.sys, 'platform', 'linux'),
                patch.object(dp.Path, 'iterdir', return_value=iter([entry])),
                patch.object(
                    dp.os, 'pidfd_open', side_effect=OSError(number, 'rejected'), create=True
                ),
            ):
                with self.assertRaises(OSError):
                    dp.processes(65004, terminate=True, sig=9)

    def test_freebsd_abi_and_owned_scope_only(self):
        self.assertEqual(ctypes.sizeof(dp.ReaperStatus), 80)
        self.assertEqual(ctypes.sizeof(dp.ReaperKill), 80)
        calls = []

        def control(cmd, value=None):
            calls.append(cmd)
            if cmd == 4:
                value.flags = 1
                value.reaper = os.getpid()
                value.descendants = 2
            if cmd == 6:
                self.assertEqual(value.flags, 0)
                self.assertEqual(value.signal, 9)

        with (
            patch.object(dp.sys, 'platform', 'freebsd15'),
            patch.object(dp, 'procctl', side_effect=control),
        ):
            scope = dp.Scope(65004)
            self.assertTrue(scope.active())
            scope.signal(9)
            self.assertEqual(calls, [2, 4, 6])
            with self.assertRaises(OSError):
                dp.processes(65004, terminate=True)

    def test_unowned_or_failed_status_is_not_empty(self):
        with patch.object(dp.sys, 'platform', 'freebsd15'), patch.object(dp, 'procctl') as control:
            scope = dp.Scope(65004)
            with self.assertRaises(OSError):
                scope.active()
            control.side_effect = OSError(errno.EPERM, 'rejected')
            with self.assertRaises(OSError):
                scope.signal(9)
            control.side_effect = OSError(errno.ESRCH, 'empty')
            scope.signal(9)

    def test_no_new_privileges_requires_confirmation(self):
        with patch.object(dp.sys, 'platform', 'freebsd15'), patch.object(dp, 'procctl') as control:
            with self.assertRaises(OSError):
                dp.no_new_privileges()

            def enable(cmd, value):
                if cmd == 20:
                    value.value = 1

            control.side_effect = enable
            dp.no_new_privileges()

    def test_solaris_launch_fails_closed(self):
        with patch.object(dp.sys, 'platform', 'sunos5'):
            self.assertFalse(dp.supported())
            with self.assertRaises(OSError):
                dp.Scope(65004)
            with self.assertRaises(OSError):
                dp.no_new_privileges()

    def test_solaris_peer_credential_is_freed(self):
        class Call:
            def __init__(self, fn):
                self.fn = fn

            def __call__(self, *args):
                return self.fn(*args)

        class Lib:
            def __init__(self):
                self.freed = []

                def get(fd, out):
                    out._obj.value = 123
                    return 0

                self.getpeerucred = Call(get)
                self.ucred_geteuid = Call(lambda pointer: 65002)
                self.ucred_free = Call(lambda pointer: self.freed.append(pointer.value))

        class Sock:
            def fileno(self):
                return 7

        lib = Lib()
        with (
            patch.object(door_broker.sys, 'platform', 'sunos5'),
            patch.object(door_broker.ctypes, 'CDLL', return_value=lib),
        ):
            self.assertEqual(peer_uid(Sock()), 65002)
            self.assertEqual(lib.freed, [123])
            lib.ucred_geteuid = Call(lambda pointer: ctypes.c_uint(-1).value)
            with self.assertRaises(OSError):
                peer_uid(Sock())
            self.assertEqual(lib.freed, [123, 123])

    def test_service_templates_keep_cleanup_and_opt_in(self):
        isolation = (ROOT / 'linux/liner-notes-door-isolation.service').read_text()
        broker = (ROOT / 'linux/liner-notes-door-broker.service').read_text()
        for role, unit in (('isolation', isolation), ('broker', broker)):
            self.assertIn('NoNewPrivileges=yes', unit)
            self.assertIn('Restart=no', unit)
            # Only the read-only preflight may run before startup. Keep rejecting
            # reset/cleanup commands that could discard a live Door reservation.
            command = (
                f'@PREFIX@/libexec/liner-notes/door-{role}'
                f' --config /etc/liner-notes/door-{role}.json'
            )
            self.assertEqual(
                [line for line in unit.splitlines() if line.startswith('Exec')],
                ['ExecStartPre=' + command + ' --check-config', 'ExecStart=' + command],
            )
        for line in (
            'KillMode=process',
            'SendSIGKILL=no',
            'TimeoutStopSec=infinity',
            'StateDirectory=liner-notes-door-isolation',
        ):
            self.assertIn(line, isolation)
        # System services default to root. Explicit User=root with seccomp on
        # systemd 257 drops CAP_SETUID despite the bounding set. Keep no ambient
        # grants; the launcher must still refuse non-root execution itself.
        self.assertFalse(
            any(
                line.startswith(('User=', 'AmbientCapabilities='))
                for line in isolation.splitlines()
            )
        )
        self.assertIn('CAP_SETUID', isolation)
        self.assertIn('User=liner_notes_broker', broker)
        self.assertIn('RestrictAddressFamilies=AF_UNIX', broker)

    def test_freebsd_uid_scan_failures_and_saved_uid(self):
        with (
            patch.object(dp.sys, 'platform', 'freebsd15'),
            patch.object(dp.subprocess, 'run') as run,
        ):
            run.return_value.stdout = '  0 0 0\n 22 22 65004\n'
            self.assertTrue(dp.processes(65004))
            self.assertFalse(dp.processes(65005))
            self.assertEqual(
                run.call_args.args[0],
                ['/bin/ps', '-ax', '-o', 'uid=', '-o', 'ruid=', '-o', 'svuid='],
            )
            # The old combined format yields a header plus only one UID column.
            for invalid in ('', '?? 0 0\n', '0 0\n', ',ruid=,svuid=\n 0\n 65004\n'):
                run.return_value.stdout = invalid
                with self.assertRaises(OSError):
                    dp.processes(65004)

    @unittest.skipUnless(sys.platform.startswith('freebsd'), 'native FreeBSD ps syntax')
    def test_native_freebsd_uid_inventory_contains_self(self):
        # Exercise the real ps parser without privileges, not a mocked Linux
        # rendering. Even restricted visibility must include the calling UID.
        self.assertTrue(dp.processes(os.getuid()))
        self.assertTrue(dp.processes(os.geteuid()))

    @unittest.skipUnless(os.name == 'posix', 'native Unix socket credentials')
    def test_native_peer_identity(self):
        with tempfile.TemporaryDirectory(prefix='door-peer-') as tmp:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
                path = str(Path(tmp) / 'peer')
                listener.bind(path)
                listener.listen(1)
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
                    client.connect(path)
                    connection, _ = listener.accept()
                    with connection:
                        self.assertEqual(peer_uid(connection), os.geteuid())
                        self.assertEqual(peer_uid(client), os.geteuid())

    @unittest.skipUnless(
        sys.platform.startswith('sunos'), 'native Solaris contract primitives only'
    )
    def test_native_solaris_contract_and_limit_primitives(self):
        # No slot UIDs, accounts, installed binaries or services are modified.
        # This cannot satisfy the full isolated-launch security acceptance gate.
        import shutil

        compiler = shutil.which('gcc')
        self.assertIsNotNone(compiler, 'Solaris CI requires its installed C compiler')
        with tempfile.TemporaryDirectory(prefix='ln-solaris-contract-') as temporary:
            binary = str(Path(temporary) / 'contract-probe')
            subprocess.run(
                [
                    compiler,
                    '-m64',
                    '-std=c11',
                    '-Wall',
                    '-Wextra',
                    '-Werror',
                    str(ROOT / 'tests/solaris_door_contract_probe.c'),
                    '-lcontract',
                    '-o',
                    binary,
                ],
                check=True,
                timeout=30,
            )
            result = subprocess.run([binary], capture_output=True, text=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stdout + '\n' + result.stderr)
            self.assertIn('PASS Solaris owned-contract cleanup', result.stdout)
            self.assertIn('ISOLATION NOT VERIFIED', result.stdout)
            self.assertFalse(result.stderr, result.stderr)
            print(result.stdout.strip())
            # Capability observation, never acceptance of a secure backend:
            # the harness records whether a nested orphan contract escapes and
            # uses an independent EOF/deadline watchdog to clean up the probe.
            result = subprocess.run(
                [binary, '--nested'], capture_output=True, text=True, timeout=15
            )
            self.assertEqual(result.returncode, 0, result.stdout + '\n' + result.stderr)
            self.assertRegex(
                result.stdout, r'OBSERVED nested contract survived outer abandonment: (yes|no)'
            )
            self.assertIn('not a containment acceptance', result.stdout)
            self.assertIn('ISOLATION NOT VERIFIED', result.stdout)
            self.assertFalse(result.stderr, result.stderr)
            print(result.stdout.strip())

    @unittest.skipUnless(sys.platform.startswith('freebsd'), 'native FreeBSD reaper')
    def test_native_freebsd_detached_descendants(self):
        # Isolated worker, same unprivileged CI UID. Never signal the caller's UID
        # or an enumerated PID; procctl targets only the worker's own descendants.
        code = r'''
import os,signal,time
from door_processes import Scope,no_new_privileges
scope=Scope(os.getuid());no_new_privileges()
r,w=os.pipe()
pid=os.fork()
if pid==0:
    os.close(r);os.setsid()
    pid=os.fork()
    if pid:os._exit(0)
    signal.signal(signal.SIGHUP,signal.SIG_IGN)
    os.write(w,b'R');os.close(w)
    while True:time.sleep(1)
os.close(w)
try:
    assert os.read(r,1)==b'R'
    assert scope.active()
finally:
    os.close(r);scope.stop()
assert not scope.active()
'''
        subprocess.run([sys.executable, '-c', code], cwd=ROOT / 'scripts', check=True, timeout=15)


if __name__ == '__main__':
    unittest.main()
