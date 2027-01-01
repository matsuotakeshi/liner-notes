"""LN-SV-056: exercise all BBS transfer slots, including the 1 GiB file limit."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

from test_zmodem_menu import (
    Client,
    LineConnector,
    PASSWORD,
    Server,
    Telnet,
    auth,
    spool_contents,
    transfer,
)
from zmodem_fixture import signal_failure
from zmodem_host_fixture import write_transfer_helper

SLOTS = 24
INTERVAL = 900
MAXIMUM = 1024**3


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


class Paced(Telnet):
    """Limit only lsz traffic. Keep Telnet negotiation and login unmodified."""

    start = None

    def send(self, data):
        if self.start is not None:
            if self.failed.is_set():
                raise AssertionError('another transfer failed')
            self.count += len(data)
            due = self.start + min(self.count / self.size, 1) * (INTERVAL + 15)
            delay = due - time.monotonic()
            if delay > 0 and self.failed.wait(delay):
                raise AssertionError('another transfer failed')
        super().send(data)
        if self.start is not None:
            self.last_send = time.monotonic()


def prepare_uploads(binary, data, members, vault, names, path):
    seed = Server(binary, data, members=members, vault=vault)
    expected = []
    try:
        for slot, name in enumerate(names):
            user = Client(seed.port)
            try:
                auth(user, name, True)
            finally:
                user.close()
            file = path / (name + '.bin')
            size = MAXIMUM if slot == 0 else 8 * 1024**2
            block = bytes([65 + slot]) * 65536
            with file.open('xb') as stream:
                for _ in range(size // len(block)):
                    stream.write(block)
            expected.append((size, digest(file)))
    finally:
        seed.close()
    return expected


def enter_vault(client, names, slot):
    client.until()
    client.cmd('LOGIN ' + names[slot], b'Password (8-128 bytes)> ')
    assert b'[' + names[slot].encode() + b' | ' in client.cmd(PASSWORD)
    client.cmd('LANG en')
    assert b'Vault (' in client.cmd('VAULT')


def start_receiver(client):
    client.cmd('U', b'> ')
    client.cmd('ZMODEM', b'> ')
    client.cmd('slot test', b'1 GiB.\r\n')
    # Wait for the host receiver's actual ZRINIT frame, keeping
    # every byte for transfer(). A menu acknowledgement is not a slot.
    while b'**\x18B01' not in client.buf:
        if b'] > ' in client.buf or len(client.buf) > 8192:
            raise AssertionError('receiver did not start')
        client.receive()


def check_publication(client, slot, code, out, start, published):
    assert code == 0, (slot, 'sender', code)
    assert b'published' in out, (slot, 'publication not confirmed')
    assert b'PONG' in client.cmd('PING'), (slot, 'session failed after publication')
    # Never count post-wire hashing or publication as traffic.
    print(
        f'slot {slot}: wire={client.last_send - start:.1f}s '
        f'publication={published - client.last_send:.1f}s',
        file=sys.stderr,
        flush=True,
    )


def check_vault(server, names, expected, spool):
    api = LineConnector('127.0.0.1', server.port, names[0], PASSWORD)
    try:
        assert sorted(api.info(n + 1) for n in range(SLOTS)) == sorted(expected)
    finally:
        api.close()
    assert not spool_contents(spool)


def report_slots(binary, overlap, intervals, expected):
    print(
        json.dumps(
            dict(
                source_sha=os.environ['GITHUB_SHA'],
                run_id=os.environ['GITHUB_RUN_ID'],
                attempt=os.environ['GITHUB_RUN_ATTEMPT'],
                runtime_sha256=digest(Path(binary)),
                slots=SLOTS,
                overlap_seconds=overlap,
                max_file_bytes=MAXIMUM,
                publication_seconds=[p - end for _, end, p in intervals],
                verified_files=expected,
                telnet=True,
                spool_empty=True,
            )
        )
    )


@contextmanager
def slot_client(port, failed, barrier):
    # map() yields in slot order, so a later worker must signal its own failure.
    client = None
    try:
        with signal_failure(failed, barrier):
            client = Paced(port)
            yield client
    finally:
        if client is not None:
            with signal_failure(failed, barrier):
                client.close()


def _synchronize_receiver(client, names, slot, barrier):
    enter_vault(client, names, slot)
    barrier.wait()
    start_receiver(client)
    barrier.wait()


def _send_and_confirm(client, slot, sender, name, path):
    if slot == 0:
        print('All 24 receivers ready', file=sys.stderr, flush=True)
    client.start = time.monotonic()
    code, out, _ = transfer(
        client,
        sender,
        ['--', name + '.bin'],
        path,
        deadline_seconds=1500,
        publication_seconds=2700 if client.size == MAXIMUM else 1500,
    )
    published = time.monotonic()
    # PING must not extend the last send timestamp used for common traffic.
    start, client.start = client.start, None
    check_publication(client, slot, code, out, start, published)
    return start, client.last_send, published


def _wire_overlap(intervals):
    assert len(intervals) == SLOTS, 'incomplete transfer intervals'
    assert all(start <= end <= published for start, end, published in intervals), intervals
    overlap = min(end for _, end, _ in intervals) - max(start for start, _, _ in intervals)
    assert overlap >= INTERVAL
    return overlap


def run(binary, ctl, receiver, sender):
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='zslots-') as tmp:
        path = Path(tmp)
        vault, members, data = path / 'vault', path / 'members', path / 'bbs'
        spool = path / 'spool'
        spool.mkdir(mode=0o700)
        subprocess.run([ctl, 'init', vault], check=True, capture_output=True)
        helper = write_transfer_helper(path, root, receiver, sender, spool, timeout=1500)
        names = [f'probe{slot:02}' for slot in range(SLOTS)]
        expected = prepare_uploads(binary, data, members, vault, names, path)

        barrier = threading.Barrier(SLOTS, timeout=120)
        failed = threading.Event()
        server = Server(
            binary,
            data,
            members=members,
            vault=vault,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
            options=['--idle-seconds', '1800'],
        )

        def upload(slot):
            with slot_client(server.port, failed, barrier) as client:
                _synchronize_receiver(client, names, slot, barrier)
                client.count, client.size, client.failed = 0, expected[slot][0], failed
                return _send_and_confirm(client, slot, sender, names[slot], path)

        try:
            with ThreadPoolExecutor(max_workers=SLOTS) as pool, signal_failure(failed, barrier):
                intervals = list(pool.map(upload, range(SLOTS)))
            overlap = _wire_overlap(intervals)
            check_vault(server, names, expected, spool)
        finally:
            server.close()
        report_slots(binary, overlap, intervals, expected)


if __name__ == '__main__':
    run(*(str(Path(item).resolve()) for item in sys.argv[1:]))
