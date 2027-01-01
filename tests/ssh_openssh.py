"""Run the OpenSSH smoke test on a real local terminal, with bounded diagnostics."""

import errno
import os
import select
import subprocess
import tempfile
import time


def _kill_ssh_child(child):
    child.kill()
    child.wait(timeout=5)


def _reap_ssh_child(child):
    """Keep the original exit status separate from test-initiated termination."""
    if child is None:
        return None, 'already exited'
    before_cleanup = child.poll()
    if before_cleanup is not None:
        child.wait(timeout=5)
        return before_cleanup, 'already exited'

    try:
        child.terminate()
        child.wait(timeout=5)
    except subprocess.TimeoutExpired:
        _kill_ssh_child(child)
        return None, 'test SIGKILL'
    except BaseException:
        # An interrupted stop is still a test failure, even after a successful reap.
        if child.poll() is None:
            _kill_ssh_child(child)
        raise
    return None, 'test SIGTERM'


class _PtyReader:
    """Preserve bytes after a prompt and a separate bounded tail for failure reports."""

    def __init__(self, master, timeout):
        self.master = master
        self.timeout = timeout
        self.output = b''
        self.pending = b''

    def until(self, marker):
        deadline = time.monotonic() + self.timeout
        while marker not in self.pending:
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.master], [], [], max(0, left))[0]:
                raise TimeoutError(f'waiting for {marker!r}')
            try:
                data = os.read(self.master, 8192)
            except OSError as exc:
                if exc.errno != errno.EIO:
                    raise
                data = b''
            if not data:
                raise EOFError(f'terminal closed before {marker!r}')
            self.output = (self.output + data)[-65536:]
            self.pending = (self.pending + data)[-65536:]
        end = self.pending.index(marker) + len(marker)
        result, self.pending = self.pending[:end], self.pending[end:]
        return result


def _start_ssh(command, slave, errors):
    import termios
    import tty

    tty.setraw(slave)
    termios.tcsetwinsize(slave, (24, 80))
    assert os.isatty(slave) and termios.tcgetwinsize(slave) == (24, 80)
    # stdin/stdout are a terminal, stderr remains separately readable.
    # Avoid preexec_fn: the SSH test already has Paramiko threads.
    return subprocess.Popen(
        command,
        stdin=slave,
        stdout=slave,
        stderr=errors,
        start_new_session=True,
        env={**os.environ, 'TERM': 'xterm'},
    )


def _finish_pty(master, slave, child):
    try:
        try:
            if slave is not None:
                os.close(slave)
        finally:
            result = _reap_ssh_child(child)
        return result
    finally:
        os.close(master)


def pty_ping(command, timeout=12):
    import pty

    master, slave = pty.openpty()
    try:
        reader = _PtyReader(master, timeout)
        errors = tempfile.TemporaryFile()
    except BaseException:
        _finish_pty(master, slave, None)
        raise

    child = None
    phase = 'start'
    failure = None
    with errors:
        try:
            child = _start_ssh(command, slave, errors)
            # A failed close must not retry a descriptor another thread could reuse.
            owned, slave = slave, None
            os.close(owned)

            phase = 'initial BBS prompt'
            reader.until(b'] > ')
            phase = 'PING response'
            os.write(master, b'PING\r')
            response = reader.until(b'] > ')
            assert b'PONG' in response, 'BBS response did not contain PONG'
            phase = 'complete'
        except Exception as exc:
            failure = f'{type(exc).__name__}: {exc}'
        finally:
            before_cleanup, cleanup = _finish_pty(master, slave, child)
            errors.seek(0, os.SEEK_END)
            errors.seek(max(0, errors.tell() - 4096))
            diagnostics = {
                'phase': phase,
                'error': failure,
                'exit_before_cleanup': before_cleanup,
                'returncode': child.returncode if child else None,
                'cleanup': cleanup,
                'stderr': errors.read(),
                'terminal_tail': reader.output[-1500:],
            }
            print('OpenSSH PTY diagnostics:', diagnostics, flush=True)
    assert failure is None, diagnostics
    return diagnostics
