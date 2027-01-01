"""Bounded mixed workload; duration is explicit and results include the actual scope."""

from contextlib import closing
from pathlib import Path
import concurrent.futures
import hashlib
import json
import subprocess
import sys
import tempfile
import threading
import time
from connection_fixture import close_in_order, connected_clients
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_mail import send
from test_stage58 import cmd, rows
from test_stage63_memory import rss

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from transfer_connectors import LineConnector


def prepare_vault(directory, ctl, mode):
    vault = directory / 'vault'
    subprocess.run([ctl, 'init', vault], check=True, capture_output=True)
    options = [
        '--database-structured' if mode == 'structured' else '--database',
        str(directory / 'liner.sqlite'),
        '--idle-seconds',
        '0',
        '--max-articles',
        '0',
        '--max-mail',
        '0',
        '--max-user-posts',
        '0',
    ]
    return vault, options


def check_admission(server):
    with connected_clients(Client, server.port, 128) as clients:
        assert b'PONG' == cmd(clients[-1], 'PING')


def open_mixed_clients(server, clients, idle):
    for i in range(32):
        client = Client(server.port)
        clients.append(client)
        auth(client, 'load' + str(i), True)
    for _ in range(32):
        idle.append(Client(server.port))


def post_and_search(client, i, last, count):
    ident = post(client, 'load71 ' + str(i), 'payload ' + str(i))
    assert ident > last
    last = ident
    count('posts')
    assert read(client, ident)[2] == 'payload ' + str(i) + '\r\n'
    assert send(client, 'load' + str(i), 'load71 private', 'private ' + str(i)) > 0
    count('mails')
    assert cmd(client, 'MAIL EXIT') == b'MAIL CLOSED'
    assert rows(client, 'FIND ALL * load71')
    count('searches')
    assert cmd(client, 'SEEN ' + str(ident)) == ('SEEN ' + str(ident)).encode()
    time.sleep(0.1)
    return last


def upload_payload(client, i, payload, digest, count):
    ident = client.begin(len(payload), digest, 'load71-' + str(i) + '.bin', 'load test')
    offset = 0
    while offset < len(payload):
        offset = client.write(ident, offset, payload[offset : offset + client.chunk_size])
    assert client.finish(ident) == (len(payload), digest)
    count('uploads')
    return ident


def verify_download(client, ident, digest, count):
    from transfer_connectors import download_begin, download_read, download_done

    size, expected = download_begin(client, ident)
    data = bytearray()
    while len(data) < size:
        chunk = download_read(client, ident, len(data))
        assert 0 < len(chunk) <= size - len(data), 'invalid download chunk length'
        data.extend(chunk)
    assert hashlib.sha256(data).hexdigest() == expected == digest
    download_done(client, ident)
    count('downloads')


def report_load(failures, counts, peak, baseline, mode, elapsed):
    assert not failures, failures
    assert min(counts.values()) > 0, counts
    assert peak - baseline < 128 * 1024 * 1024, (baseline, peak)
    print(
        json.dumps(
            dict(
                mode=mode,
                seconds=round(elapsed, 2),
                peak_connections_checked=128,
                mixed_connections=64,
                posting_clients=24,
                transfer_clients=8,
                baseline_rss=baseline,
                peak_rss=peak,
                counts=counts,
            )
        )
    )


def measure_mixed_load(server, writer, transfer, baseline, stop):
    peak = baseline
    start = time.monotonic()
    with concurrent.futures.ThreadPoolExecutor(max_workers=32) as pool:
        try:
            jobs = [pool.submit(writer, i) for i in range(24)] + [
                pool.submit(transfer, i) for i in range(24, 32)
            ]
            while any(not j.done() for j in jobs):
                peak = max(peak, rss(server.proc))
                time.sleep(1)
            for j in jobs:
                j.result()
        finally:
            # Signal before executor shutdown waits for a full load interval.
            stop.set()
    elapsed = time.monotonic() - start
    return peak, elapsed


def start_load_server(binary, directory, vault, options):
    return Server(
        binary, directory / 'notes', members=directory / 'members', vault=vault, options=options
    )


def check_restart(binary, directory, vault, options):
    with (
        closing(start_load_server(binary, directory, vault, options)) as server,
        closing(Client(server.port)) as client,
    ):
        auth(client, 'load0')
        assert rows(client, 'FIND ALL * load71')


class _MixedWorkers:
    """One deadline and synchronized progress for the writers and file transfers."""

    def __init__(self, server, clients):
        self.server = server
        self.clients = clients
        self.failures = []
        self.stop = threading.Event()
        self.counts = dict(posts=0, mails=0, searches=0, uploads=0, downloads=0)
        self.lock = threading.Lock()

    def _count(self, key):
        with self.lock:
            self.counts[key] += 1

    def _fail(self, error):
        with self.lock:
            self.failures.append(repr(error))
        self.stop.set()

    def _running(self):
        return time.monotonic() < self.deadline and not self.stop.is_set()

    def _writer(self, i):
        client = self.clients[i]
        last = 0
        try:
            while self._running():
                last = post_and_search(client, i, last, self._count)
        except BaseException as error:
            self._fail(error)

    def _transfer(self, i):
        try:
            # Release the registration socket before opening this owner's transfer socket.
            self.clients[i].close()
            peer = LineConnector('127.0.0.1', self.server.port, 'load' + str(i), PASSWORD)
            with closing(peer):
                self._exchange_files(peer, i)
        except BaseException as error:
            self._fail(error)

    def _exchange_files(self, client, i):
        payload = bytes(range(256)) * 256
        digest = hashlib.sha256(payload).hexdigest()
        while self._running():
            ident = upload_payload(client, i, payload, digest, self._count)
            verify_download(client, ident, digest, self._count)
            time.sleep(0.5)

    def measure(self, seconds, mode):
        baseline = rss(self.server.proc)
        self.deadline = time.monotonic() + seconds
        peak, elapsed = measure_mixed_load(
            self.server, self._writer, self._transfer, baseline, self.stop
        )
        report_load(self.failures, self.counts, peak, baseline, mode, elapsed)


def run(binary, ctl, seconds, mode):
    binary, ctl = map(lambda x: str(Path(x).resolve()), (binary, ctl))
    with tempfile.TemporaryDirectory(prefix='mixed71-') as tmp:
        directory = Path(tmp)
        vault, options = prepare_vault(directory, ctl, mode)
        with closing(start_load_server(binary, directory, vault, options)) as server:
            clients = []
            idle = []
            workers = _MixedWorkers(server, clients)
            try:
                check_admission(server)
                open_mixed_clients(server, clients, idle)
                workers.measure(seconds, mode)
            finally:
                workers.stop.set()
                close_in_order(clients + idle)
        check_restart(binary, directory, vault, options)
    print(
        'PASS mixed post/read/search/mail/upload/download, 128 connection admission, bounded memory and clean restart'
    )


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4])
