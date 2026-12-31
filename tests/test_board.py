"""Stage 2 real-socket and on-disk acceptance tests; no third-party modules."""

import concurrent.futures
from contextlib import ExitStack, closing, contextmanager
import pathlib
import subprocess
import sys
import tempfile
import threading
import time
import os
from test_runtime import Client, test_wait_timeout


class Server:
    def __init__(
        self,
        binary,
        store,
        preexec_fn=None,
        members=None,
        catalog=None,
        menu=False,
        language=None,
        telnet=False,
        admins=None,
        menu_dir=None,
        bind=None,
        vault=None,
        zhelper=None,
        options=None,
        port=0,
    ):
        args = (
            [binary]
            + (options or [])
            + (['--zmodem-helper', str(zhelper)] if zhelper else [])
            + (['--vault-dir', str(vault)] if vault is not None else [])
            + (['--bind', bind] if bind is not None else [])
            + (['--menu-dir', str(menu_dir)] if menu_dir is not None else [])
            + (['--admins', str(admins)] if admins else [])
            + (['--telnet'] if telnet else [])
            + (['--menu'] if menu else [])
            + (['--lang', language] if language else [])
            + [str(port), str(store)]
            + ([str(members)] if members else [])
            + ([str(catalog)] if catalog else [])
        )
        self.proc = subprocess.Popen(
            args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, preexec_fn=preexec_fn
        )
        self.port = self._wait_for_listener()
        self.expected_errors = []

    def _reap_child(self):
        # EOF can mean a child crash. Retain its exit status before any kill.
        status = self.proc.poll()
        if status is None:
            self.proc.kill()
        self.proc.wait()
        return status

    @contextmanager
    def observe_exit(self):
        """Close both pipes after the caller waits and reads diagnostics, even on failure."""
        with closing(self.proc.stdout), closing(self.proc.stderr):
            try:
                yield self.proc
                if self.proc.returncode is None:
                    raise AssertionError('test did not wait for the server to exit')
            finally:
                if self.proc.returncode is None:
                    self._reap_child()

    def _wait_for_listener(self):
        result = []
        with ExitStack() as failed:
            failed.callback(self.proc.stderr.close)
            failed.callback(self.proc.stdout.close)
            try:
                reader = threading.Thread(
                    target=lambda: result.append(self.proc.stdout.readline()), daemon=True
                )
                reader.start()
                reader.join(float(os.environ.get("LINER_TEST_START_TIMEOUT", "5")))
                if result and result[0].startswith('LISTEN '):
                    port = int(result[0].split()[-1])
                    failed.pop_all()
                    return port
            except BaseException:
                self._reap_child()
                raise

            exit_before_cleanup = self._reap_child()
            raise AssertionError(
                (
                    'startup',
                    result,
                    'exit_before_cleanup',
                    exit_before_cleanup,
                    'exit_after_cleanup',
                    self.proc.returncode,
                    'stderr',
                    self.proc.stderr.read(),
                )
            )

    def close(self, crash=False, *, error_check=None):
        with self.observe_exit() as proc:
            timeout = test_wait_timeout("LINER_TEST_STOP_TIMEOUT", 5)
            if crash:
                proc.kill()
            else:
                proc.terminate()
            try:
                proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired as error:
                self._fail_slow_shutdown(timeout, error)
            errors = proc.stderr.read()
        if error_check is None:
            assert errors.splitlines() == self.expected_errors, errors
        else:
            error_check(errors)

    def _fail_slow_shutdown(self, timeout, error):
        # Keep a finite watchdog; collect a bounded process-state
        # snapshot before killing the slow child for diagnostics.
        try:
            state = subprocess.run(
                ['ps', '-o', 'stat=,rss=,etime=', '-p', str(self.proc.pid)],
                capture_output=True,
                text=True,
                timeout=2,
                check=False,
            ).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            state = 'unavailable'
        self.proc.kill()
        self.proc.wait()
        raise AssertionError(
            (
                f'shutdown exceeded {timeout:g} seconds after terminate',
                'ps',
                state,
                'exit_after_kill',
                self.proc.returncode,
                'stderr',
                self.proc.stderr.read(),
            )
        ) from error


def post(c, title, body, parent=None):
    cmd = f'REPLY {parent} {title}' if parent else f'POST {title}'
    c.send((cmd + '\r\n').encode())
    c.expect(b'EDIT end with . or /CANCEL')
    for line in body.split('\n'):
        if line.startswith('.'):
            line = '.' + line
        c.send((line + '\r\n').encode())
    c.send(b'.\r\n')
    answer = c.line()
    assert answer.startswith(b'SAVED '), answer
    return int(answer.split()[1])


def read(c, number):
    c.send(f'READ {number}\n'.encode())
    return read_reply(c, number)


def read_reply(c, number):
    header = c.line().split()
    assert header[:2] == [b'ARTICLE', str(number).encode()], header
    parent = int(header[3])
    title = c.line()
    assert title.startswith(b'TITLE ')
    size = c.line()
    assert size.startswith(b'BODY ')
    n = int(size.split()[1])
    while len(c.buf) < n:
        data = c.sock.recv(8192)
        assert data
        c.buf += data
    body, c.buf = c.buf[:n], c.buf[n:]
    c.expect(b'END')
    return parent, title[6:].decode(), body.decode()


def mixed_replies(a, b):
    """A new worker result must not overwrite either peer's queued frame or next command."""
    for first, second in ((a, b), (b, a)):
        first.send(b'READ 1\nREAD 999\nPING\n')
        second.send(b'READ 999\nREAD 3\nPING\n')
        second.expect(b'ERR no article')
        assert read_reply(second, 3) == (1, '返信その2', '応答2\r\n')
        second.expect(b'PONG')
        assert read_reply(first, 1) == (0, '最初の投稿', 'こんにちは\r\nEND\r\n.\r\n2行目\r\n')
        first.expect(b'ERR no article')
        first.expect(b'PONG')
    print('PASS: worker replies, empty results and pipelined input stay with each session')


def reject_store(binary, path, check_bytes=True):
    before = path.read_bytes() if check_bytes else None
    p = subprocess.run(
        [binary, '0', str(path)],
        capture_output=True,
        timeout=test_wait_timeout("LINER_TEST_STOP_TIMEOUT", 5),
    )
    assert p.returncode != 0 and (
        b'board:' in p.stderr or (not check_bytes and b'catalog:' in p.stderr)
    ), (p.returncode, p.stderr)
    if check_bytes:
        assert path.read_bytes() == before, 'rejected store was modified'


def check_cancelled_draft(author, reader):
    author.send(b'POST unfinished\n')
    author.expect(b'EDIT end with . or /CANCEL')
    author.send(b'partial draft\n')
    reader.send(b'PING\n')
    reader.expect(b'PONG')
    author.send(b'/CANCEL\n')
    author.expect(b'CANCELLED')
    reader.send(b'LIST\n')
    reader.expect(b'LIST 0')
    reader.expect(b'END NEXT 0')


def check_multiline_replies(author, reader):
    first = post(author, '最初の投稿', 'こんにちは\nEND\n.\n2行目')
    assert first == 1
    assert read(reader, 1) == (0, '最初の投稿', 'こんにちは\r\nEND\r\n.\r\n2行目\r\n')
    first_reply = post(reader, '返信その1', '応答1', 1)
    second_reply = post(author, '返信その2', '応答2', 1)
    assert read(author, first_reply)[0] == read(reader, second_reply)[0] == 1
    mixed_replies(author, reader)
    print('PASS: draft isolation/cancel, UTF-8 bytes, multiline read, two replies')


def check_rejected_posts(reader):
    reader.send(b'REPLY 999 missing\n')
    reader.expect(b'ERR no parent')
    reader.send(b'READ 999\n')
    reader.expect(b'ERR no article')
    reader.send(b'LIST 999999999999999999999\n')
    reader.expect(b'ERR article number')
    reader.send(b'POST ' + b'x' * 81 + b'\n')
    reader.expect(b'ERR title 1..80 bytes, no controls')
    reader.send(b'POST empty\n')
    reader.expect(b'EDIT end with . or /CANCEL')
    reader.send(b'.\n')
    reader.expect(b'ERR empty body')
    reader.send(b'/CANCEL\n')
    reader.expect(b'CANCELLED')
    print('PASS: invalid parent/id/title and empty body do not create articles')


def check_concurrent_posts(server, reader):
    def concurrent_post(i):
        client = Client(server.port)
        try:
            return post(client, f'parallel-{i}', f'body-{i}')
        finally:
            client.close()

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        ids = list(pool.map(concurrent_post, range(16)))
    assert sorted(ids) == list(range(4, 20)), ids
    reader.send(b'LIST\n')
    reader.expect(b'LIST 19')
    for i in range(1, 6):
        assert reader.line().startswith(f'{i} '.encode())
    reader.expect(b'END NEXT 6')
    print('PASS: concurrent posts receive unique contiguous IDs; list pagination')


def check_board_session(binary, store):
    # The isolated Door consumer imports Server without the other test fixtures.
    from connection_fixture import connected_clients

    server = Server(binary, store)
    with closing(server), connected_clients(Client, server.port, 2) as (author, reader):
        check_cancelled_draft(author, reader)
        check_multiline_replies(author, reader)
        check_rejected_posts(reader)

        check_concurrent_posts(server, reader)
        reject_store(binary, store, check_bytes=False)
        print('PASS: second process cannot open the same store')


def crash_after_post(binary, store):
    from connection_fixture import crash_with_clients

    server = Server(binary, store)
    # Closing the socket first races SIGKILL against the userlog's
    # disconnect write, testing a truncated log instead of article durability.
    with crash_with_clients(server, Client, 1) as (client,):
        assert read(client, 1)[1] == '最初の投稿'
        assert read(client, 2)[0] == read(client, 3)[0] == 1
        assert post(client, 'after restart', 'persist') == 20


def check_recovery_and_disconnect(binary, store):
    with closing(Server(binary, store)) as server:
        with closing(Client(server.port)) as client:
            assert read(client, 20) == (0, 'after restart', 'persist\r\n')
            client.send(b'POST disconnected draft\n')
            client.expect(b'EDIT end with . or /CANCEL')
            client.send(b'not committed\n')
        time.sleep(0.1)
        with closing(Client(server.port)) as client:
            client.send(b'LIST 20\n')
            client.expect(b'LIST 20')
            assert client.line() == b'20 0 after restart'
            client.expect(b'END NEXT 0')
    print('PASS: clean restart and forced process termination retain acknowledged posts')
    print('PASS: disconnected draft is not saved')


def check_damaged_stores(binary, root, store):
    original = store.read_bytes()
    corrupt = root / 'corrupt.dat'
    raw = bytearray(original)
    raw[-12] ^= 1
    corrupt.write_bytes(raw)
    reject_store(binary, corrupt)
    partial = root / 'partial.dat'
    partial.write_bytes(original[:-10])
    reject_store(binary, partial)
    for length in (7, 8 + 15):
        short = root / f'short-{length}.dat'
        short.write_bytes(original[:length])
        reject_store(binary, short)
    version = root / 'version.dat'
    version.write_bytes(b'RTBOARD9' + original[8:])
    reject_store(binary, version)
    print('PASS: corrupt/truncated/unknown-version files rejected without modification')


def check_short_write(binary, root):
    from connection_fixture import connected_clients
    from fault_io import journal_write_limit

    limited_file_size = journal_write_limit(128)

    broken = root / 'limited.dat'
    server = Server(binary, broken, preexec_fn=limited_file_size, options=["--user-log", "-"])
    with closing(server), connected_clients(Client, server.port, 2) as (client, peer):
        client.send(b'POST failure\n')
        client.expect(b'EDIT end with . or /CANCEL')
        client.send(b'cannot fit\n.\n')
        client.expect(b'ERR storage uncertain; restart inspection required')
        peer.send(b'PING\n')
        peer.expect(b'PONG')
        peer.send(b'LIST\n')
        peer.expect(b'LIST 0')
        peer.expect(b'END NEXT 0')
        client.send(b'POST again\n')
        client.expect(b'EDIT end with . or /CANCEL')
        client.send(b'no more writes\n.\n')
        client.expect(b'ERR storage unavailable')
    assert broken.stat().st_size == 128
    reject_store(binary, broken)
    print('PASS: real OS short-write failure is not acknowledged/published; peers survive')


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='rtbbs-stage2-') as temp:
        root = pathlib.Path(temp)
        store = root / 'board.dat'
        check_board_session(binary, store)
        crash_after_post(binary, store)
        check_recovery_and_disconnect(binary, store)
        check_damaged_stores(binary, root, store)
        if os.name == 'posix':
            check_short_write(binary, root)


if __name__ == '__main__':
    run(sys.argv[1])
