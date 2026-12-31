"""Same Telnet connection: interrupted reception then a fresh ZUPLOAD."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile
import subprocess
import shlex
import hashlib
import socket
import time
from connection_fixture import tracked_connections
from member_fixture import login_member
from test_members import PASSWORD
from zmodem_fixture import UploadStation, relay_until_cut, start_upload_sender
from test_telnet import Client as Telnet
from test_zmodem_menu import transfer
from zmodem_host_fixture import write_transfer_helper
from transfer_connectors import LineConnector


def cut_sender(c, sender, source, name):
    left, right = socket.socketpair()
    with closing(left):
        proc = None
        try:
            with closing(right):
                proc = start_upload_sender(right, sender, source, [name])
            left.setblocking(False)
            pending = bytearray(c.buf)
            c.buf = b''
            deadline = time.monotonic() + 15
            relay_until_cut(c, left, pending, 700000, deadline, poll_interval=0.02)
            # Kill only the client transfer engine; retain this BBS/Telnet connection.
            proc.kill()
            proc.wait(timeout=5)
            c.buf = bytes(pending) + c.buf
        finally:
            if proc is not None and proc.poll() is None:
                proc.kill()
                proc.wait()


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
    helper = write_transfer_helper(directory, root, str(wrapper), sender, spool, timeout=5)
    return count, helper


def login(client):
    login_member(client, 'alice', PASSWORD)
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
    print('REPRODUCED: second ZUPLOAD rejected before lrz starts; same connection remains usable')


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
        station = UploadStation(directory)
        subprocess.run([ctl, 'init', str(station.vault)], check=True, capture_output=True)
        count, helper = write_transfer_helpers(directory, receiver, sender, root, station.spool)
        server = station.start(binary, helper)
        with closing(server), tracked_connections() as track:
            client = track(Telnet(server.port))
            api = track(LineConnector('127.0.0.1', server.port, 'alice', PASSWORD))
            server.expected_errors = ['ZMODEM failure: TIMEOUT']
            login(client)
            partial, data = interrupt_upload(client, sender, station.source, station.spool, count)
            client.cmd('ZUPLOAD retry', b'1 GiB.\r\n')
            if mode == 'blocked':
                check_blocked(client, count, partial, data)
                return
            check_fresh_uploads(client, sender, station.source, api, station.spool, count, data)
            print(
                'PASS: real timeout retains partial; next two ZUPLOADs on same Telnet connection start lrz and publish exact payload; original partial preserved'
            )


if __name__ == '__main__':
    run(*sys.argv[1:])
