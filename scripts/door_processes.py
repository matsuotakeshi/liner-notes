"""OS-specific lifetime/privilege barriers for isolated Door workers.

FreeBSD ABI: sys/sys/procctl.h and sys/sys/_types.h (13+).
Only the calling worker's reaper subtree is signalled, never a ps-derived PID.
Solaris deliberately fails closed until a contract/privilege backend is tested.
"""

import ctypes
import errno
import os
from pathlib import Path
import signal
import subprocess
import sys
import time


def supported():
    return sys.platform.startswith('freebsd') or (
        sys.platform.startswith('linux')
        and hasattr(os, 'pidfd_open')
        and hasattr(signal, 'pidfd_send_signal')
    )


def _freebsd_uid_in_use(uid):
    # Read only. Saved/real/effective IDs all reserve a dedicated slot.
    # FreeBSD consumes everything after '=' as that column's header.
    # Repeat -o so empty headers do not swallow the remaining UID columns.
    result = subprocess.run(
        ['/bin/ps', '-ax', '-o', 'uid=', '-o', 'ruid=', '-o', 'svuid='],
        env={'PATH': '/bin:/usr/bin', 'LC_ALL': 'C'},
        capture_output=True,
        text=True,
        timeout=5,
        check=True,
    )
    rows = [line.split() for line in result.stdout.splitlines() if line.strip()]
    if not rows or any(len(row) != 3 or not all(v.isdecimal() for v in row) for row in rows):
        raise OSError('Cannot establish slot UID availability')
    return any(uid in map(int, row) for row in rows)


def _linux_live_uid(status, uid):
    lines = status.splitlines()
    values = next(line for line in lines if line.startswith('Uid:')).split()[1:]
    if uid not in map(int, values):
        return False
    state = next(line for line in lines if line.startswith('State:')).split()[1]
    return state != 'Z'


def processes(uid, terminate=False, sig=None):
    if sys.platform.startswith('freebsd'):
        if terminate:
            raise OSError('FreeBSD signalling requires an owned reaper scope')
        return _freebsd_uid_in_use(uid)
    if not sys.platform.startswith('linux'):
        raise OSError('Process isolation unsupported on this OS')
    if sig is None:
        sig = signal.SIGKILL
    active = False
    for entry in Path('/proc').iterdir():
        if not entry.name.isdecimal():
            continue
        handle = None
        try:
            try:
                handle = os.pidfd_open(int(entry.name))
            except OSError as error:
                if error.errno == errno.EINVAL:
                    # A process can disappear between /proc enumeration and
                    # pidfd acquisition. Only a missing status permits the
                    # existing FileNotFoundError path below; a present process
                    # or an unreadable status must still fail closed.
                    (entry / 'status').stat()
                raise
            # CPython's automatic buffering probes the file with TCGETS.
            # A procfs status file is never a terminal. One AVC per process
            # on every cleanup pass can stall the isolated worker on Rocky.
            with (entry / 'status').open('r', buffering=8192) as stream:
                status = stream.read()
            if not _linux_live_uid(status, uid):
                continue
            active = True
            if terminate:
                signal.pidfd_send_signal(handle, sig)
        except (ProcessLookupError, FileNotFoundError):
            pass
        finally:
            if handle is not None:
                os.close(handle)
    return active


class ReaperStatus(ctypes.Structure):
    _fields_ = [
        ('flags', ctypes.c_uint),
        ('children', ctypes.c_uint),
        ('descendants', ctypes.c_uint),
        ('reaper', ctypes.c_int),
        ('pid', ctypes.c_int),
        ('reserved', ctypes.c_uint * 15),
    ]


class ReaperKill(ctypes.Structure):
    _fields_ = [
        ('signal', ctypes.c_int),
        ('flags', ctypes.c_uint),
        ('subtree', ctypes.c_int),
        ('killed', ctypes.c_uint),
        ('failed_pid', ctypes.c_int),
        ('reserved', ctypes.c_uint * 15),
    ]


def procctl(command, value=None):
    libc = ctypes.CDLL(None, use_errno=True)
    call = libc.procctl
    call.argtypes = [ctypes.c_int, ctypes.c_int64, ctypes.c_int, ctypes.c_void_p]
    call.restype = ctypes.c_int
    if call(os.P_PID, os.getpid(), command, ctypes.byref(value) if value is not None else None):
        number = ctypes.get_errno()
        raise OSError(number, 'procctl rejected')


def no_new_privileges():
    if sys.platform.startswith('freebsd'):
        procctl(19, ctypes.c_int(1))  # PROC_NO_NEW_PRIVS_CTL / ENABLE
        status = ctypes.c_int()
        procctl(20, status)
        if status.value != 1:
            raise OSError('no-new-privileges verification failed')
    elif sys.platform.startswith('linux'):
        if ctypes.CDLL(None, use_errno=True).prctl(38, 1, 0, 0, 0):
            raise OSError('no-new-privileges unavailable')
    else:
        raise OSError('Privilege isolation unsupported on this OS')


def linux_subreaper():
    if ctypes.CDLL(None, use_errno=True).prctl(36, 1, 0, 0, 0):
        raise OSError('subreaper unavailable')


class Scope:
    """Created in a single-use supervisor child before it forks any Door."""

    def __init__(self, uid):
        self.uid = uid
        self.freebsd = sys.platform.startswith('freebsd')
        if self.freebsd:
            procctl(2)  # PROC_REAP_ACQUIRE
        elif sys.platform.startswith('linux'):
            linux_subreaper()
        else:
            raise OSError('Process isolation unsupported on this OS')

    def active(self):
        if not self.freebsd:
            return processes(self.uid)
        status = ReaperStatus()
        procctl(4, status)
        if not status.flags & 1 or status.reaper != os.getpid():
            raise OSError('Reaper ownership lost')
        return bool(status.descendants)

    def signal(self, sig):
        if not self.freebsd:
            processes(self.uid, terminate=True, sig=sig)
            return
        try:
            procctl(6, ReaperKill(signal=sig))  # all descendants, kernel-held identities
        except OSError as error:
            if error.errno != errno.ESRCH:
                raise

    def reap(self):
        while True:
            try:
                child, _ = os.waitpid(-1, os.WNOHANG)
                if not child:
                    return
            except ChildProcessError:
                return

    def stop(self):
        self.signal(signal.SIGHUP)
        time.sleep(0.25)
        # Never release the durable slot reservation before cleanup completes.
        while True:
            self.signal(signal.SIGKILL)
            self.reap()
            if not self.active():
                self.reap()
                return
            time.sleep(0.05)


def delegated_cgroup():
    """Locate the system service's delegated cgroup v2 subtree."""
    rows = Path('/proc/self/cgroup').read_text().splitlines()
    unified = [row.removeprefix('0::') for row in rows if row.startswith('0::')]
    if len(unified) != 1:
        raise OSError('cgroup v2 is required for shared Door isolation')
    relative = Path(unified[0])
    if not relative.is_absolute() or relative == Path('/') or '..' in relative.parts:
        raise OSError('a dedicated system service cgroup is required')
    root = Path('/sys/fs/cgroup').joinpath(*relative.parts[1:])
    if root.stat().st_uid != 0 or root.stat().st_mode & 0o022:
        raise OSError('unsafe Door cgroup ownership')
    if not all(
        (root / name).is_file() for name in ('cgroup.procs', 'cgroup.events', 'cgroup.kill')
    ):
        raise OSError('cgroup v2 launch and kill controls are required')
    return root


class CgroupScope:
    """Only descendants assigned to this launch's root-owned cgroup are killed."""

    def __init__(self, root, launch):
        linux_subreaper()
        self.path = root / ('liner-door-' + launch)
        self.path.mkdir(mode=0o700)
        try:
            if not (self.path / 'cgroup.kill').is_file():
                raise OSError('launch cgroup cannot kill its descendants')
        except BaseException:
            self.path.rmdir()
            raise

    def attach(self, pid):
        (self.path / 'cgroup.procs').write_text(str(pid), encoding='ascii')

    def stop(self):
        (self.path / 'cgroup.kill').write_text('1', encoding='ascii')
        while True:
            events = dict(
                row.split() for row in (self.path / 'cgroup.events').read_text().splitlines()
            )
            if events['populated'] == '0':
                # cgroup.events excludes zombies. Reap the original child
                # and any orphaned descendants before releasing the slot.
                while True:
                    try:
                        os.waitpid(-1, 0)
                    except ChildProcessError:
                        break
                self.path.rmdir()
                return
            time.sleep(0.05)
