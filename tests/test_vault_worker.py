# Deterministic blocked hash: BBS stays responsive; revocation prevents publication.

import shlex
import os

import hashlib
import pathlib
import subprocess
import sys
import tempfile
import threading
import time
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_network_transfer import fails
from transfer_connectors import BinaryConnector, LineConnector


def build_delay_shim(shim):
    subprocess.run(
        [
            *shlex.split(os.environ.get('CC', 'cc')),
            *shlex.split(os.environ.get('CFLAGS', '')),
            '-shared',
            '-fPIC',
            '-pthread',
            str(pathlib.Path(__file__).with_name('slow_vault_io.c')),
            '-o',
            str(shim),
        ],
        check=True,
    )


def register_members(server):
    for name in ('alice', 'bob'):
        client = Client(server.port)
        try:
            auth(client, name, True)
        finally:
            client.close()


def seed_pending_uploads(binary, ctl, vault, data, users, admins):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    server = Server(binary, data, members=users, vault=vault)
    try:
        register_members(server)
        uploader = BinaryConnector('127.0.0.1', server.port, 'bob', PASSWORD)
        payload = bytes(range(256)) * 2
        digest = hashlib.sha256(payload).hexdigest()
        ids = []
        for _ in range(2):
            ident = uploader.begin(len(payload), digest, 'data.bin', 'worker test')
            uploader.write(ident, 0, payload)
            ids.append(ident)
        uploader.close()
    finally:
        server.close()
    admins.write_text('1\n')
    return payload, digest, ids


def delay_environment(ident, vault, shim, gate, marker):
    gate.touch()
    marker.unlink(missing_ok=True)
    env = {
        'LD_PRELOAD': str(shim),
        'SLOW_VAULT_INODE': str((vault / f'{ident:08d}.part').stat().st_ino),
        'SLOW_VAULT_GATE': str(gate),
        'SLOW_VAULT_MARKER': str(marker),
    }
    return env


def start_with_delay(binary, data, users, vault, admins, env):
    previous = {k: os.environ.get(k) for k in env}
    os.environ.update(env)
    try:
        server = Server(binary, data, members=users, vault=vault, admins=admins)
    finally:
        for k, v in previous.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
    return server


def check_responsive_reader(reader, worker, marker):
    auth(reader, 'alice')
    worker.start()
    deadline = time.monotonic() + 5
    while not marker.exists() and time.monotonic() < deadline:
        time.sleep(0.01)
    assert marker.exists(), 'hash did not reach gate'
    start = time.monotonic()
    article = post(reader, 'worker remains available', 'hello')
    assert read(reader, article)[2].strip() == 'hello'
    assert time.monotonic() - start < 2, 'BBS blocked by vault hashing'


def revoke_upload(disconnect, uploader, admin):
    if disconnect:
        import socket

        uploader.protocol.wire.sock.shutdown(socket.SHUT_RDWR)
        uploader.close()
        time.sleep(0.2)
    else:
        admin.protocol.request('SUSPEND 2', lambda x: x == b'SUSPENDED 2')


def check_authorized_retry(server, ident, payload, digest):
    resumed = BinaryConnector('127.0.0.1', server.port, 'bob', PASSWORD)
    try:
        assert resumed.finish(ident) == (len(payload), digest)
    finally:
        resumed.close()


def check_blocked_upload(server, ident, disconnect, gate, marker, payload, digest):
    admin = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    uploader = BinaryConnector('127.0.0.1', server.port, 'bob', PASSWORD)
    reader = Client(server.port)
    outcome = []

    def finish():
        try:
            outcome.append(uploader.finish(ident))
        except (ValueError, OSError):
            outcome.append('rejected')

    worker = threading.Thread(target=finish)
    try:
        check_responsive_reader(reader, worker, marker)
        revoke_upload(disconnect, uploader, admin)
        gate.unlink()
        worker.join(5)
        assert not worker.is_alive() and outcome == ['rejected'], outcome
        assert admin.status(ident)[0] == 'ACTIVE'
        fails(lambda: admin.info(ident), 'no file')
        if not disconnect:
            admin.protocol.request('RESUME 2', lambda x: x == b'RESUMED 2')
        check_authorized_retry(server, ident, payload, digest)
    finally:
        gate.unlink(missing_ok=True)
        if worker.ident:
            worker.join(5)
        reader.close()
        uploader.close()
        admin.close()
        server.close()


def run(binary, ctl):
    if os.name != 'posix':
        print('SKIP: LD_PRELOAD worker isolation requires POSIX')
        return
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='worker-isolation-') as d:
        directory = pathlib.Path(d)
        vault = directory / 'vault'
        users = directory / 'users'
        data = directory / 'bbs'
        admins = directory / 'admins'
        gate = directory / 'gate'
        marker = directory / 'marker'
        shim = directory / 'slow.so'
        build_delay_shim(shim)
        payload, digest, ids = seed_pending_uploads(binary, ctl, vault, data, users, admins)
        for ident, disconnect in zip(ids, (False, True)):
            env = delay_environment(ident, vault, shim, gate, marker)
            server = start_with_delay(binary, data, users, vault, admins, env)
            check_blocked_upload(server, ident, disconnect, gate, marker, payload, digest)
    print(
        'PASS: blocked vault hash allows BBS read/write; suspend/disconnect deny publication; authorized retry succeeds'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
