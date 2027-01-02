"""Exercise the host's real Telnet client through a pseudo terminal (POSIX)."""

from contextlib import closing
import os
import pathlib
import select
import shutil
import signal
import sys
import tempfile
import time
from test_board import Server
from test_runtime import test_wait_timeout


def check_registration(fd, until, start_wait, entry):
    assert b'Liner notes' in until(b'] > ', start_wait, 'initial prompt')
    os.write(fd, b'REGISTER nativeclient\r')
    until(b'Password (8-128 bytes)> ')
    os.write(fd, b'native-client-secret-2468\r')
    result = until(b'] > ')
    assert b'Logged in as nativeclient' in result
    assert b'native-client-secret' not in result, 'native client echoed password'
    os.write(fd, (b'\x1d' if entry else b'') + b'PING\r')
    assert b'PONG' in until(b'] > ')


def check_post_and_read(fd, until):
    os.write(fd, b'POST\r')
    until(b'title (up to 80 bytes)> ')
    os.write(fd, b'Native Telnet\r')
    until(b'Body > ')
    os.write(fd, b'Written through a real terminal\r')
    until(b'Body > ')
    os.write(fd, b'.\r')
    assert b'Saved article #1' in until(b'] > ')
    os.write(fd, b'1\r')
    assert b'Written through a real terminal' in until(b'] > ')


def confirm_quit(fd, until):
    os.write(fd, b'Q\r')
    until(b'(Y/[N]) > ')
    os.write(fd, b'Y\r')
    until(b'Thank you. Goodbye.')


def _terminal_reader(fd, client):
    """Keep bytes beyond the prompt for the next dialogue step."""
    buffer = b''

    def until(marker, timeout=10, phase="dialogue"):
        nonlocal buffer
        deadline = time.monotonic() + timeout
        while marker not in buffer:
            left = deadline - time.monotonic()
            details = ("native Telnet timeout", phase, timeout, client, buffer)
            assert left > 0, details
            ready, _, _ = select.select([fd], [], [], left)
            assert ready, details
            chunk = os.read(fd, 8192)
            assert chunk, buffer
            buffer += chunk
        end = buffer.index(marker) + len(marker)
        result, buffer = buffer[:end], buffer[end:]
        return result

    return until


def _signal_client(pid, sig):
    try:
        os.kill(pid, sig)
    except ProcessLookupError:
        pass  # Closing the PTY may already have stopped the child.


def _wait_client(pid):
    deadline = time.monotonic() + 5
    while os.waitpid(pid, os.WNOHANG)[0] == 0:
        if time.monotonic() >= deadline:
            raise TimeoutError('native Telnet client did not exit within 5 seconds')
        time.sleep(0.01)


def _reap_client(pid, fd):
    try:
        os.close(fd)
    finally:
        try:
            _signal_client(pid, signal.SIGTERM)
            _wait_client(pid)
        except ChildProcessError:
            raise  # Never signal a PID that is no longer our child.
        except BaseException:
            # Only force a still-running child. A successful reap does not
            # turn the initial timeout or interruption into a passing test.
            if os.waitpid(pid, os.WNOHANG)[0] == 0:
                _signal_client(pid, signal.SIGKILL)
                _wait_client(pid)
            raise


def run(binary, entry=None):
    if os.name != 'posix':
        print('SKIP: native Telnet PTY check requires POSIX')
        return
    import pty

    client = shutil.which('telnet')
    if not client:
        print('SKIP: native telnet client is not installed')
        return
    start_wait = test_wait_timeout("LINER_TEST_TELNET_START_TIMEOUT", 10)
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='telnet-client-') as directory:
        station = pathlib.Path(directory)
        server = Server(
            binary,
            station / 'board',
            members=station / 'users',
            telnet=True,
            menu=True,
            language='en',
        )
        parent_pid = os.getpid()
        try:
            pid, fd = pty.fork()
        except BaseException:
            if os.getpid() == parent_pid:
                server.close()
            raise
        if pid == 0:
            os.environ['TERM'] = 'xterm'
            if entry:
                os.execv('/bin/sh', ['/bin/sh', entry, str(server.port)])
            os.execv(client, [client, '-8', '127.0.0.1', str(server.port)])

        # Only the parent owns the BBS process.
        with closing(server):
            try:
                until = _terminal_reader(fd, client)
                check_registration(fd, until, start_wait, entry)
                check_post_and_read(fd, until)
                confirm_quit(fd, until)
                print(
                    'PASS: native Telnet client via PTY: register, no local password echo, post/read and quit'
                )
            finally:
                _reap_client(pid, fd)


if __name__ == '__main__':
    run(sys.argv[1])
