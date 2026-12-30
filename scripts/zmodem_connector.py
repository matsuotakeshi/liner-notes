"""POSIX ZMODEM process adapter. No BBS, account, or vault-file dependencies.

Use audited lrzsz 0.13.1 executables as separate programs, never a shell.
The caller supplies a private staging directory, transport FDs and a live
authorization callback. File contents never share the diagnostic channel.
"""

import select
import contextlib
import os
import pathlib
import re
import shutil
import signal
import stat
import subprocess
import tempfile
import time


def configured_limit(key, maximum):
    value = int(os.environ.get('LINER_LIMIT_' + key, str(maximum)))
    if not 1 <= value <= maximum:
        raise ValueError('Invalid transfer limit: ' + key)
    return value


MAX_BYTES = configured_limit('FILE', 1024 * 1024 * 1024)
MAX_BATCH_BYTES = configured_limit('BATCH_BYTES', 16 * 1024 * 1024 * 1024)
MAX_BATCH_FILES = configured_limit('BATCH_FILES', 16)


class TransferFailure(ValueError):
    def __init__(self, message, code="TRANSFER"):
        super().__init__(message)
        self.code = code


def safe_name(name):
    try:
        encoded = name.encode('utf-8')
    except UnicodeError as error:
        raise TransferFailure('Invalid UTF-8 filename') from error
    if (
        not encoded
        or len(encoded) > 100
        or name.startswith('.')
        or any(c in name for c in '/\\:')
        or any(ord(c) < 32 or 127 <= ord(c) <= 159 for c in name)
    ):
        raise TransferFailure('Invalid filename')
    return name


def _staged_size(path, *, batch):
    """Use one metadata snapshot for both admission and batch accounting."""
    safe_name(path.name)
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
        raise TransferFailure(
            'Invalid batch file' if batch else 'Staging entry is not a private regular file'
        )
    if info.st_size > MAX_BYTES:
        raise TransferFailure('Invalid batch file' if batch else 'File exceeds configured limit')
    return info.st_size


def staged_file(directory, required=False):
    """Reject a batch, paths, links, devices, or oversized output before import."""
    entries = list(pathlib.Path(directory).iterdir())
    if len(entries) > 1 or (required and len(entries) != 1):
        raise TransferFailure('Exactly one file is required')
    if not entries:
        return None
    path = entries[0]
    _staged_size(path, batch=False)
    return path


def staged_files(directory, required=False):
    entries = list(pathlib.Path(directory).iterdir())
    if len(entries) > MAX_BATCH_FILES or (required and not entries):
        raise TransferFailure('Batch requires 1..16 files')
    total = 0
    for path in entries:
        total += _staged_size(path, batch=True)
    if total > MAX_BATCH_BYTES:
        raise TransferFailure('Batch exceeds 16 GiB')
    return sorted(entries)


def _batch_sources(paths):
    """Validate the outgoing directory without reordering the sender's receipt list."""
    if not 1 <= len(paths) <= MAX_BATCH_FILES:
        raise TransferFailure('Batch requires 1..16 files')
    paths = [pathlib.Path(path) for path in paths]
    directory = paths[0].parent.resolve()
    for path in paths:
        safe_name(path.name)
        if path.is_symlink() or not path.is_file() or path.parent.resolve() != directory:
            raise TransferFailure('Invalid batch source')
    if len(set(path.name for path in paths)) != len(paths) or set(directory.iterdir()) != set(
        paths
    ):
        raise TransferFailure('Unexpected or duplicate batch file')
    if (
        any(p.stat().st_size > MAX_BYTES for p in paths)
        or sum(p.stat().st_size for p in paths) > MAX_BATCH_BYTES
    ):
        raise TransferFailure('Configured batch capacity exceeded')
    return directory, paths


@contextlib.contextmanager
def raw_terminal(fd):
    """Restore terminal flags even after timeout, failed authentication or signals."""
    import termios
    import tty

    saved = termios.tcgetattr(fd) if os.isatty(fd) else None
    try:
        if saved is not None:
            tty.setraw(fd, termios.TCSANOW)
        yield
    finally:
        if saved is not None:
            termios.tcflush(fd, termios.TCIFLUSH)
            termios.tcsetattr(fd, termios.TCSANOW, saved)


def child_limits(file_limit=MAX_BYTES):
    import resource

    os.umask(0o077)
    for kind, value in (
        (resource.RLIMIT_FSIZE, file_limit),
        (resource.RLIMIT_CORE, 0),
        (resource.RLIMIT_CPU, 60),
    ):
        _, hard = resource.getrlimit(kind)
        value = value if hard == resource.RLIM_INFINITY else min(value, hard)
        resource.setrlimit(kind, (value, value))


class TransferRelay:
    """Bounded, nonblocking wire relay; activity means bytes actually moved.

    Do not count authorization polling or a merely writable socket as progress.
    Drain the engine's final handshake before returning the terminal to the BBS.
    """

    BUFFER_LIMIT = 65536

    def __init__(self, proc, input_fd, output_fd):
        self.proc = proc
        self.input = input_fd
        self.output = output_fd
        self.to_engine = bytearray()
        self.to_peer = bytearray()
        self.eof = False
        self.peer_eof = False
        self.input_closed = False
        self.child_input = proc.stdin.fileno()
        self.flags = {
            fd: os.get_blocking(fd)
            for fd in {input_fd, output_fd, proc.stdin.fileno(), proc.stdout.fileno()}
        }
        for fd in self.flags:
            os.set_blocking(fd, False)

    def _read_ready(self, fd, engine_output):
        """Drain one input and report only bytes received from the peer."""
        from_engine = fd == engine_output
        buffer = self.to_peer if from_engine else self.to_engine
        try:
            data = os.read(fd, min(4096, self.BUFFER_LIMIT - len(buffer)))
        except BlockingIOError:
            return False
        except ConnectionResetError as error:
            if fd != self.input:
                raise
            raise TransferFailure('Peer disconnected') from error
        if not data:
            if from_engine:
                self.eof = True
            else:
                self.peer_eof = True
        buffer.extend(data)
        return not from_engine and bool(data)

    def _write_ready(self, fd):
        """Keep unwritten bytes queued and report only bytes sent to the peer."""
        buffer = self.to_peer if fd == self.output else self.to_engine
        try:
            n = os.write(fd, buffer)
        except BlockingIOError:
            return False
        except ConnectionResetError as error:
            if fd != self.output:
                raise
            raise TransferFailure('Peer disconnected') from error
        except BrokenPipeError:
            if fd == self.child_input:
                buffer.clear()
                return False
            raise TransferFailure('Peer disconnected')
        del buffer[:n]
        return fd == self.output and bool(n)

    def _poll_ready(self, engine_output):
        """Pause reads at capacity, but drain queued output even after the engine exits."""
        accepting_input = self.proc.poll() is None and not self.input_closed
        reads = [engine_output] if not self.eof and len(self.to_peer) < self.BUFFER_LIMIT else []
        if accepting_input and not self.peer_eof and len(self.to_engine) < self.BUFFER_LIMIT:
            reads.append(self.input)
        writes = []
        if accepting_input and self.to_engine:
            writes.append(self.child_input)
        if self.to_peer:
            writes.append(self.output)
        return select.select(reads, writes, [], 0.02)

    def step(self):
        engine_output = self.proc.stdout.fileno()
        ready_r, ready_w, _ = self._poll_ready(engine_output)
        # Always service every ready descriptor, even after peer activity.
        activity = False
        for fd in ready_r:
            if self._read_ready(fd, engine_output):
                activity = True
        for fd in ready_w:
            if self._write_ready(fd):
                activity = True
        if self.peer_eof and not self.to_engine and not self.input_closed:
            # A sender can close immediately after its final handshake. Deliver
            # buffered bytes and EOF; the engine receipt decides success.
            self.flags.pop(self.child_input, None)
            self.proc.stdin.close()
            self.input_closed = True
        return activity

    def done(self):
        return self.proc.poll() is not None and self.eof and not self.to_peer

    def send_abort(self):
        # The old direct wire let lrzsz emit its abort bytes on
        # termination. Preserve that behavior through the relay.
        self.to_peer.extend(b'\x18' * 8 + b'\x08' * 8)
        until = time.monotonic() + 1
        try:
            while not self.done() and time.monotonic() < until:
                self.step()
        except (OSError, ValueError):
            pass

    def close(self):
        for fd, blocking in self.flags.items():
            try:
                os.set_blocking(fd, blocking)
            except OSError:
                pass
        self.proc.stdin.close()
        self.proc.stdout.close()


class TransferJournal:
    """Track per-file receipts separately from the final, complete session check."""

    LIMIT = 65536

    def __init__(self, directory, protocol, paths, completed):
        self.path = pathlib.Path(directory) / 'engine.log'
        self.protocol = protocol
        self.file_marker = (' proto=' + protocol + ' filename=').encode()
        self.paths = paths
        self.completed = completed
        self.notified = set()

    @staticmethod
    def _successful(row):
        # Filename text can contain status markers. Only the last one counts.
        return row.rsplit(b' status=', 1)[-1].split(b' ', 1)[0] == b'ok'

    def check_if_present(self):
        if not self.path.exists():
            return False
        if self.path.stat().st_size > self.LIMIT:
            raise TransferFailure('Oversized engine journal')
        return True

    def report_completed(self):
        if not self.completed or not self.check_if_present():
            return
        # Ignore a partial last line while the engine may still be writing.
        rows = self.path.read_bytes().split(b'\n')[:-1]
        records = [row for row in rows if self.file_marker in row]
        if len(records) > len(self.paths):
            raise TransferFailure('Unexpected transfer receipt')
        for index, row in enumerate(records):
            if index not in self.notified and self._successful(row):
                self.completed(self.paths[index])
                self.notified.add(index)

    def read_final(self):
        # Exit zero can also mean that the peer skipped an existing file.
        if not self.path.exists() or self.path.stat().st_size > self.LIMIT:
            raise TransferFailure('Missing or oversized engine journal')
        return self.path.read_bytes()

    def verify(self, rows, expected_files):
        # lrzsz adds a session summary after multi-file transfers.
        # Accept it only when the completed count matches exactly.
        if expected_files > 1:
            marker = (' proto=' + self.protocol + ' files_ok=' + str(expected_files) + ' ').encode()
            if (
                len(rows) != expected_files + 1
                or marker not in rows[-1]
                or b' filename=' in rows[-1]
            ):
                raise TransferFailure('Incomplete ZMODEM batch summary')
            rows = rows[:-1]
        if len(rows) != expected_files or any(
            self.file_marker not in row or not self._successful(row) for row in rows
        ):
            raise TransferFailure('All expected ZMODEM files must complete')


class ZmodemProcess:
    """A transfer engine can be replaced without changing publication workflows."""

    def __init__(
        self,
        receiver='lrz',
        sender='lsz',
        timeout=120,
        process_group=True,
        protocol='z',
        filename=None,
        expected_size=None,
        x_variant='x',
        file_limit=MAX_BYTES,
        lease_fd=None,
        scratch_directory=None,
        keep_incomplete=False,
    ):
        if os.name != 'posix':
            raise TransferFailure('ZMODEM entry requires a POSIX host')
        if not 1 <= timeout <= 3600:
            raise TransferFailure('Timeout must be 1..3600 seconds')
        self.receiver = receiver
        self.sender = sender
        self.timeout = timeout
        self.process_group = process_group
        if protocol not in ('z', 'x', 'y'):
            raise TransferFailure('Unknown process protocol')
        self.file_limit = file_limit
        self.scratch_directory = scratch_directory
        self.keep_incomplete = keep_incomplete
        self.lease_fds = () if lease_fd is None else (lease_fd,)
        self.x_variant = x_variant
        self.protocol = protocol
        self.filename = filename
        self.expected_size = expected_size

    @staticmethod
    def executable(name):
        path = shutil.which(str(name))
        if not path:
            raise TransferFailure('lrzsz executable was not found')
        path = str(pathlib.Path(path).resolve())
        # Version output is local administrator-selected executable data.
        result = subprocess.run(
            [path, '--version'],
            capture_output=True,
            timeout=5,
            env={'PATH': os.defpath, 'LC_ALL': 'C'},
        )
        if result.returncode or not re.search(rb'\((?:GNU )?lrzsz\) 0\.13\.1\b', result.stdout):
            raise TransferFailure('This prototype requires lrzsz 0.13.1')
        return path

    def _stop_process(self, proc):
        """Reap an unfinished engine before flushing the abort sequence."""

        def signal_engine(sig):
            try:
                (os.killpg if self.process_group else os.kill)(proc.pid, sig)
            except ProcessLookupError:
                pass

        signal_engine(signal.SIGTERM)
        try:
            proc.wait(timeout=1)
        except subprocess.TimeoutExpired:
            signal_engine(signal.SIGKILL)
            proc.wait()

    def _monitor(self, relay, journal, directory, authorize, *, started, receive, expected_files):
        """Measure idle time from launch, counting wire activity and staged file growth."""
        last_progress = started
        received_sizes = ()
        next_check = started
        while not relay.done():
            if relay.step():
                last_progress = time.monotonic()
            now = time.monotonic()
            if receive:
                (staged_files if expected_files == 0 else staged_file)(directory)
                sizes = tuple(sorted((p.name, p.stat().st_size) for p in directory.iterdir()))
                if sizes != received_sizes:
                    received_sizes = sizes
                    last_progress = now
            if now - last_progress >= self.timeout:
                raise TransferFailure('ZMODEM transfer timed out', 'TIMEOUT')
            journal.check_if_present()
            if now >= next_check:
                authorize()
                next_check = time.monotonic() + 1
            journal.report_completed()
        journal.report_completed()

    def _verify_transfer(self, journal, directory, authorize, *, receive, expected_files):
        """Validate all receipts and recheck permission before declaring completion."""
        self.last_journal = journal.read_final()
        rows = self.last_journal.splitlines()
        if receive and expected_files == 0:
            expected_files = len(staged_files(directory, required=True))
        journal.verify(rows, expected_files)
        authorize()
        if receive:
            if expected_files > 1:
                staged_files(directory, required=True)
            else:
                staged_file(directory, required=True)

    @staticmethod
    def _environment(directory, resume):
        # Do not inherit engine options, journal paths, loader overrides or
        # credentials from the parent environment.
        env = {'PATH': os.defpath, 'HOME': str(directory), 'LC_ALL': 'C', 'ZMODEM_RESTRICTED': '1'}
        # lrz Restricted=2 forbids every existing file, including resume.
        # Its default Restricted=1 still rejects absolute/.. paths and uses
        # O_NOFOLLOW for every component. Only private resume directories use it.
        if resume:
            del env['ZMODEM_RESTRICTED']
        return env

    def _command(self, executable, arguments, journal, resume):
        return (
            [
                executable,
                {'z': '--zmodem', 'x': '--xmodem', 'y': '--ymodem'}[self.protocol],
                '--binary',
            ]
            + ([] if resume else ['--restricted'])
            + ['--quiet', '--escape', '--syslog=off', '--journal', str(journal.path)]
            + arguments
        )

    def _run(
        self,
        executable,
        arguments,
        directory,
        input_fd,
        output_fd,
        authorize,
        receive,
        expected_files=1,
        resume=False,
        completed=None,
        paths=None,
    ):
        executable = self.executable(executable)
        directory = pathlib.Path(directory).resolve()
        authorize()
        env = self._environment(directory, resume)
        started = time.monotonic()
        proc = None
        relay = None
        transfer_complete = False
        if receive and self.protocol == 'z' and self.keep_incomplete:
            arguments = ['--keep-incomplete', *arguments]
        with (
            tempfile.TemporaryDirectory(
                prefix='liner-zmodem-log-', dir=self.scratch_directory
            ) as logs,
            raw_terminal(input_fd),
        ):
            journal = TransferJournal(logs, self.protocol, paths, completed)
            try:
                proc = subprocess.Popen(
                    self._command(executable, arguments, journal, resume),
                    cwd=directory,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    env=env,
                    close_fds=True,
                    start_new_session=self.process_group,
                    pass_fds=self.lease_fds,
                    preexec_fn=lambda: child_limits(self.file_limit),
                )
                relay = TransferRelay(proc, input_fd, output_fd)
                self._monitor(
                    relay,
                    journal,
                    directory,
                    authorize,
                    started=started,
                    receive=receive,
                    expected_files=expected_files,
                )
                if proc.returncode:
                    raise TransferFailure('ZMODEM peer cancelled or transfer failed')
                self._verify_transfer(
                    journal, directory, authorize, receive=receive, expected_files=expected_files
                )
                transfer_complete = True
            finally:
                if proc is not None and proc.poll() is None:
                    self._stop_process(proc)
                if relay is not None:
                    if not transfer_complete:
                        relay.send_abort()
                    relay.close()
                journal.report_completed()

    def receive(self, directory, input_fd, output_fd, authorize):
        if list(pathlib.Path(directory).iterdir()):
            raise TransferFailure('Receive directory must be empty')
        args = ['--protect']
        if self.protocol == 'x':
            if (
                self.filename is None
                or self.expected_size is None
                or not 0 <= self.expected_size <= self.file_limit
            ):
                raise TransferFailure('XMODEM requires filename and exact size')
            args += ([] if self.x_variant == 's' else ['--with-crc']) + [
                '--',
                safe_name(self.filename),
            ]
        self._run(self.receiver, args, directory, input_fd, output_fd, authorize, True)
        path = staged_file(directory, required=True)
        if self.protocol == 'x':
            # XMODEM has no size field. Never guess by stripping trailing 0x1a.
            size = path.stat().st_size
            if not self.expected_size <= size <= self.expected_size + 1023:
                raise TransferFailure('XMODEM size mismatch')
            with path.open('r+b') as f:
                f.seek(self.expected_size)
                padding = f.read()
                if any(x not in (0, 26) for x in padding):
                    raise TransferFailure('XMODEM padding mismatch')
                f.truncate(self.expected_size)
                f.flush()
                os.fsync(f.fileno())
        return path

    def receive_many(self, directory, input_fd, output_fd, authorize):
        if list(pathlib.Path(directory).iterdir()):
            raise TransferFailure('Receive directory must be empty')
        self._run(
            self.receiver,
            ['--protect'],
            directory,
            input_fd,
            output_fd,
            authorize,
            True,
            expected_files=0,
        )
        return staged_files(directory, required=True)

    def _verify_resume_receiver(self):
        import json
        import hashlib

        executable = pathlib.Path(self.executable(self.receiver))
        marker = pathlib.Path(
            os.environ.get(
                'LINER_NOTES_RESUME_RECEIPT',
                str(executable.with_name(executable.name + '.liner-notes-resume.json')),
            )
        )
        try:
            verified = json.loads(marker.read_text())
        except (OSError, ValueError) as error:
            raise TransferFailure(
                'Build the stage56 CRC-corrected receiver before resuming', 'RECEIVER'
            ) from error
        if verified != {
            'patch': 'crc32-lp64-v1',
            'sha256': hashlib.sha256(executable.read_bytes()).hexdigest(),
        }:
            raise TransferFailure('Resume receiver does not match its build receipt', 'RECEIVER')

    def _resume_receive(self, directory, input_fd, output_fd, authorize, *, batch):
        inspect_stage = staged_files if batch else staged_file
        inspect_stage(directory, required=True)
        self._verify_resume_receiver()
        # Double -r compares the retained prefix by ZCRC before requesting data.
        self._run(
            self.receiver,
            ['--resume', '--resume'],
            directory,
            input_fd,
            output_fd,
            authorize,
            True,
            expected_files=0 if batch else 1,
            resume=True,
        )
        return inspect_stage(directory, required=True)

    def receive_resume(self, directory, input_fd, output_fd, authorize):
        return self._resume_receive(directory, input_fd, output_fd, authorize, batch=False)

    def receive_many_resume(self, directory, input_fd, output_fd, authorize):
        return self._resume_receive(directory, input_fd, output_fd, authorize, batch=True)

    def send(self, path, input_fd, output_fd, authorize):
        path = pathlib.Path(path).resolve()
        safe_name(path.name)
        if staged_file(path.parent, required=True) != path:
            raise TransferFailure('Unexpected sending file')
        self._run(
            self.sender,
            (['--1k'] if self.protocol == 'x' and self.x_variant == 'k' else [])
            + ['--protect', '--', path.name],
            path.parent,
            input_fd,
            output_fd,
            authorize,
            False,
        )

    def send_many(self, paths, input_fd, output_fd, authorize, completed=None):
        directory, paths = _batch_sources(paths)
        self._run(
            self.sender,
            ['--protect', '--'] + [path.name for path in paths],
            directory,
            input_fd,
            output_fd,
            authorize,
            False,
            expected_files=len(paths),
            completed=completed,
            paths=paths,
        )
