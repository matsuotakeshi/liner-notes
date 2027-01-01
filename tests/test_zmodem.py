"""Real lrzsz interoperability on FreeBSD/POSIX, including runtime publication.

Usage: python3 tests/test_zmodem.py ./runtime ./vaultctl /prefix/bin/lrz /prefix/bin/lsz
"""

from test_zmodem_workflows import spool_contents
from contextlib import ExitStack, closing, contextmanager
import hashlib
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
from connection_fixture import stop_peer, tracked_connections
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_zmodem_workflows import fails
from transfer_connectors import LineConnector
from zmodem_fixture import prepare_transfer_dirs
import vault_zmodem as gateway
from zmodem_connector import ZmodemProcess
from transfer_terminal_fixture import terminal_baseline, assert_timeout_cleanup


def _finish_child(child, *, graceful):
    if child.poll() is not None:
        return
    if not graceful:
        stop_peer(child, terminate_first=False)
        return
    try:
        child.terminate()
        child.wait(timeout=2)
    except subprocess.TimeoutExpired:
        stop_peer(child, terminate_first=False)
    except BaseException:
        if child.poll() is None:
            stop_peer(child, terminate_first=False)
        raise


def _start_child(cleanup, endpoint, command, *, graceful=False, **options):
    """Own the child and diagnostic pipe before closing any parent descriptor."""
    child = subprocess.Popen(
        command, stdin=endpoint, stdout=endpoint, stderr=subprocess.PIPE, **options
    )
    cleanup.callback(child.stderr.close)
    cleanup.callback(_finish_child, child, graceful=graceful)
    return child


def peer(executable, arguments, directory, action):
    command = [executable, '--binary', '--quiet', '--escape', '--syslog=off'] + arguments
    with ExitStack() as cleanup:
        local, remote = socket.socketpair()
        with closing(local):
            with closing(remote):
                proc = _start_child(cleanup, remote, command, graceful=True, cwd=directory)
            result = action(local.fileno())
            assert proc.wait(timeout=5) == 0, proc.stderr.read()
            return result


def register_users(binary, data, users, vault):
    bbs = Server(binary, data, members=users, vault=vault)
    try:
        for name in ('alice', 'bob'):
            client = Client(bbs.port)
            try:
                auth(client, name, True)
            finally:
                client.close()
    finally:
        bbs.close()


def check_round_trips(client, engine, bbs, spool, sender, receiver, origin, target):
    for number, payload in enumerate((bytes(range(256)) * 257 + b'\r\n\0\xff\x1b[2J', b'')):
        filename = f'payload-{number}.bin'
        (origin / filename).write_bytes(payload)
        receipt = peer(
            sender,
            ['--', filename],
            origin,
            lambda fd: gateway.receive(client, engine, '127.0.0.1', bbs.port, 'bob', spool, fd, fd),
        )
        ident, size, digest = receipt
        assert (size, digest) == (len(payload), hashlib.sha256(payload).hexdigest())
        peer(
            receiver,
            ['--restricted'],
            target,
            lambda fd: gateway.send(client, engine, ident, spool, fd, fd, name=filename),
        )
        assert (target / filename).read_bytes() == payload
        assert not spool_contents(spool)
        # A receiver skipping an existing file must not be called success.
        fails(
            lambda: peer(
                receiver,
                ['--restricted', '--protect'],
                target,
                lambda fd: gateway.send(client, engine, ident, spool, fd, fd, name=filename),
            )
        )


def check_rejected_uploads(client, engine, bbs, spool, sender, origin, vault, workdir):
    def expect_rejection(arguments):
        fails(
            lambda: peer(
                sender,
                arguments,
                origin,
                lambda fd: gateway.receive(
                    client, engine, '127.0.0.1', bbs.port, 'bob', spool, fd, fd
                ),
            )
        )

    journal = (vault / 'index.dat').read_bytes()
    # Batches must never publish even their first successfully received file.
    expect_rejection(['--', 'payload-0.bin', 'payload-1.bin'])
    assert (vault / 'index.dat').read_bytes() == journal and not spool_contents(spool)
    outside = workdir / 'outside.bin'
    outside.write_bytes(b'unchanged source')
    expect_rejection(['--full-path', '--', '../outside.bin'])
    assert outside.read_bytes() == b'unchanged source'
    assert (vault / 'index.dat').read_bytes() == journal and not spool_contents(spool)
    with (origin / 'oversize.bin').open('wb') as f:
        f.truncate(1024 * 1024 * 1024 + 1024)
    expect_rejection(['--', 'oversize.bin'])
    assert (vault / 'index.dat').read_bytes() == journal and not spool_contents(spool)
    return journal


def check_cancellation(client, engine, bbs, spool, vault, journal):
    local_sock, peer_sock = socket.socketpair()
    with closing(peer_sock), closing(local_sock):
        peer_sock.sendall(b'\x18' * 8 + b'\x08' * 8)
        peer_sock.shutdown(socket.SHUT_WR)
        fails(
            lambda: gateway.receive(
                client,
                engine,
                '127.0.0.1',
                bbs.port,
                'bob',
                spool,
                local_sock.fileno(),
                local_sock.fileno(),
            )
        )
    assert (vault / 'index.dat').read_bytes() == journal and not spool_contents(spool)


@contextmanager
def _password_pipe():
    payload = (PASSWORD + '\n').encode()
    secret_r, secret_w = os.pipe()
    try:
        try:
            written = os.write(secret_w, payload)
            if written != len(payload):
                raise OSError('Short write to test password pipe')
        finally:
            os.close(secret_w)
        yield secret_r
    finally:
        os.close(secret_r)


def _publication_command(bbs, receiver, sender, spool, secret_r):
    script = pathlib.Path(__file__).resolve().parents[1] / 'scripts/vault_zmodem.py'
    return [
        sys.executable,
        str(script),
        'receive',
        '--host',
        '127.0.0.1',
        '--port',
        str(bbs.port),
        '--user',
        'bob',
        '--receiver',
        receiver,
        '--sender',
        sender,
        '--lang',
        'en',
        '--password-fd',
        str(secret_r),
        '--spool-root',
        str(spool),
    ]


def check_cli_publication(bbs, receiver, sender, spool, origin):
    # Close the parent's copies immediately after each spawn. On interruption,
    # stop the gateway before the sender, even if only the gateway started.
    with ExitStack() as sender_cleanup, ExitStack() as gateway_cleanup:
        local_sock, peer_sock = socket.socketpair()
        with closing(peer_sock):
            with closing(local_sock), _password_pipe() as secret_r:
                command = _publication_command(bbs, receiver, sender, spool, secret_r)
                entry = _start_child(gateway_cleanup, local_sock, command, pass_fds=(secret_r,))
            partner = _start_child(
                sender_cleanup,
                peer_sock,
                [sender, '--quiet', '--binary', '--syslog=off', '--', 'payload-0.bin'],
                cwd=origin,
            )
        assert partner.wait(timeout=20) == 0, partner.stderr.read()
        assert entry.wait(timeout=20) == 0, entry.stderr.read()
        notice = entry.stderr.read()
        assert b'Published file #' in notice and PASSWORD.encode() not in notice
    assert not spool_contents(spool)


def check_timeout_cleanup(client, receiver, sender, bbs, spool):
    # Timeout restores terminal flags and reaps the receiver process.
    import pty

    with ExitStack() as cleanup:
        master, slave = pty.openpty()
        cleanup.callback(os.close, slave)
        cleanup.callback(os.close, master)
        before = terminal_baseline(slave)
        started = time.monotonic()
        fails(
            lambda: gateway.receive(
                client,
                ZmodemProcess(receiver, sender, 1),
                '127.0.0.1',
                bbs.port,
                'bob',
                spool,
                slave,
                slave,
            )
        )
        assert_timeout_cleanup(slave, before, time.monotonic() - started)
    assert not spool_contents(spool)


def check_live_revocation(client, admin, receiver, sender, bbs, spool, vault, journal):
    # Revoke the actual BBS session while the ZMODEM child is running.
    class Revoke(ZmodemProcess):
        def receive(self, directory, stdin, stdout, authorize):
            count = 0

            def checked():
                nonlocal count
                count += 1
                if count == 2:
                    admin.protocol.request('SUSPEND 2', lambda x: x == b'SUSPENDED 2')
                authorize()

            return super().receive(directory, stdin, stdout, checked)

    local_sock, peer_sock = socket.socketpair()
    with closing(peer_sock), closing(local_sock):
        fails(
            lambda: gateway.receive(
                client,
                Revoke(receiver, sender, 5),
                '127.0.0.1',
                bbs.port,
                'bob',
                spool,
                local_sock.fileno(),
                local_sock.fileno(),
            )
        )
    assert (vault / 'index.dat').read_bytes() == journal and not spool_contents(spool)


def run(binary, ctl, receiver, sender):
    binary, ctl, receiver, sender = [
        str(pathlib.Path(executable).resolve()) for executable in (binary, ctl, receiver, sender)
    ]
    engine = ZmodemProcess(receiver, sender, timeout=15)
    engine.executable(receiver)
    engine.executable(sender)
    with tempfile.TemporaryDirectory(prefix='zmodem-test-') as directory:
        workdir = pathlib.Path(directory)
        vault = workdir / 'vault'
        users = workdir / 'users'
        data = workdir / 'bbs'
        admins = workdir / 'admins'
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        register_users(binary, data, users, vault)
        admins.write_text('1\n')
        bbs = Server(binary, data, members=users, vault=vault, admins=admins)
        with closing(bbs), tracked_connections() as track:
            client = track(LineConnector('127.0.0.1', bbs.port, 'bob', PASSWORD))
            admin = track(LineConnector('127.0.0.1', bbs.port, 'alice', PASSWORD))
            spool, origin, target = prepare_transfer_dirs(workdir, source_name='origin')
            check_round_trips(client, engine, bbs, spool, sender, receiver, origin, target)
            journal = check_rejected_uploads(
                client, engine, bbs, spool, sender, origin, vault, workdir
            )
            check_cancellation(client, engine, bbs, spool, vault, journal)
            check_cli_publication(bbs, receiver, sender, spool, origin)
            journal = (vault / 'index.dat').read_bytes()
            check_timeout_cleanup(client, receiver, sender, bbs, spool)
            check_live_revocation(client, admin, receiver, sender, bbs, spool, vault, journal)
    print(
        'PASS: real lrzsz 0.13.1 send/receive, all-byte/empty roundtrip, SHA-256 publication, skipped files, batch/cancel/timeout rejection, PTY restoration and live member revocation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
