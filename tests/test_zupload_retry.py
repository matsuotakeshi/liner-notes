"""Same Telnet connection: interrupted reception then a fresh ZUPLOAD."""

from pathlib import Path
import sys
import tempfile
import subprocess
import shlex
import hashlib
import socket
import select
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_zmodem_menu import transfer
from transfer_connectors import LineConnector


def cut_sender(c, sender, source, name):
    left, right = socket.socketpair()
    proc = subprocess.Popen(
        [sender, '--binary', '--quiet', '--escape', '--syslog=off', '--', name],
        cwd=source,
        stdin=right,
        stdout=right,
        stderr=subprocess.DEVNULL,
    )
    right.close()
    left.setblocking(False)
    pending = bytearray(c.buf)
    c.buf = b''
    sent = 0
    deadline = time.monotonic() + 15
    try:
        while sent < 700000:
            assert time.monotonic() < deadline
            reads, writes, _ = select.select([left, c.sock], [left] if pending else [], [], 0.02)
            if left in writes:
                try:
                    n = left.send(pending)
                    del pending[:n]
                except BlockingIOError:
                    pass
            if left in reads:
                data = left.recv(min(8192, 700000 - sent))
                assert data
                c.send(data.replace(b'\xff', b'\xff\xff'))
                sent += len(data)
            if c.sock in reads:
                c.receive()
                pending.extend(c.buf)
                c.buf = b''
        # Kill only the client transfer engine; retain this BBS/Telnet connection.
        proc.kill()
        proc.wait(timeout=5)
        c.buf = bytes(pending) + c.buf
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        left.close()


def write_transfer_helpers(directory, receiver, sender, root, spool):
    count = directory / 'starts'
    wrapper = directory / 'receiver'
    wrapper.write_text(
        '#!/bin/sh\ncase "$1" in --zmodem) echo start >> '
        + shlex.quote(str(count))
        + ' ;; esac\nexec '
        + shlex.quote(receiver)
        + ' "$@"\n'
    )
    wrapper.chmod(0o700)
    helper = directory / 'helper'
    helper.write_text(
        '#!/bin/sh\nexec '
        + shlex.join(
            [
                sys.executable,
                str(root / 'scripts/zmodem_host.py'),
                '--receiver',
                str(wrapper),
                '--sender',
                sender,
                '--spool-root',
                str(spool),
                '--timeout',
                '5',
            ]
        )
        + ' -- "$@"\n'
    )
    helper.chmod(0o700)
    return count, helper


def register_uploader(binary, notes, users):
    server = Server(binary, notes, members=users)
    member = Client(server.port)
    auth(member, 'alice', True)
    member.close()
    server.close()


def login(client):
    client.until()
    client.cmd('LOGIN alice', b'> ')
    client.cmd(PASSWORD)
    client.cmd('PAGER OFF')


def interrupt_upload(client, sender, source, spool, count):
    original = bytes(range(256)) * 8192
    (source / 'partial.bin').write_bytes(original)
    client.cmd('ZUPLOAD retry', b'1 GiB.\r\n')
    cut_sender(client, sender, source, 'partial.bin')
    assert b'Transfer timed out' in client.until()
    assert b'PONG' in client.cmd('PING')
    partial = next(spool.glob('pending-*/data/partial.bin'))
    data = partial.read_bytes()
    assert 0 < len(data) < len(original)
    assert count.read_text().splitlines() == ['start']
    return partial, data


def check_blocked(client, count, partial, data):
    assert b'failed or cancelled' in client.until()
    assert count.read_text().splitlines() == ['start']
    assert partial.read_bytes() == data
    print(
        'REPRODUCED: second ZUPLOAD rejected before lrz starts; same connection remains usable'
    )


def publish_fresh(connection, engine, folder):
    code, out, err = transfer(connection, engine, ['--', 'fresh.bin'], folder)
    assert code == 0 and b'published' in out, (code, out, err)


def check_fresh_uploads(client, sender, source, api, spool, count, data):
    payload = b'fresh upload after interruption'
    (source / 'fresh.bin').write_bytes(payload)
    publish_fresh(client, sender, source)
    assert api.info(1) == (len(payload), hashlib.sha256(payload).hexdigest())
    saved = list(spool.glob('retained-*/data/partial.bin'))
    assert len(saved) == 1 and saved[0].read_bytes() == data
    assert not list(spool.glob('pending-*'))
    assert count.read_text().splitlines() == ['start', 'start']
    # A third fresh transfer also succeeds; no stale active-transfer accounting.
    client.cmd('ZUPLOAD next', b'1 GiB.\r\n')
    publish_fresh(client, sender, source)
    assert api.info(2) == api.info(1)


def run(binary, ctl, receiver, sender, mode='fixed'):
    binary, ctl, receiver, sender = map(
        lambda x: str(Path(x).resolve()), (binary, ctl, receiver, sender)
    )
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='zupload-retry-') as tmp:
        directory = Path(tmp)
        spool = directory / 'spool'
        source = directory / 'source'
        spool.mkdir()
        source.mkdir()
        vault = directory / 'vault'
        notes = directory / 'notes'
        users = directory / 'users'
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        count, helper = write_transfer_helpers(directory, receiver, sender, root, spool)
        register_uploader(binary, notes, users)
        server = Server(
            binary,
            notes,
            members=users,
            vault=vault,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
        )
        client = Telnet(server.port)
        api = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        try:
            server.expected_errors = ['ZMODEM failure: TIMEOUT']
            login(client)
            partial, data = interrupt_upload(client, sender, source, spool, count)
            client.cmd('ZUPLOAD retry', b'1 GiB.\r\n')
            if mode == 'blocked':
                check_blocked(client, count, partial, data)
                return
            check_fresh_uploads(client, sender, source, api, spool, count, data)
            print(
                'PASS: real timeout retains partial; next two ZUPLOADs on same Telnet connection start lrz and publish exact payload; original partial preserved'
            )
        finally:
            client.close()
            api.close()
            server.close()


if __name__ == '__main__':
    run(*sys.argv[1:])
