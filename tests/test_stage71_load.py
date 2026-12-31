"""Bounded mixed workload; duration is explicit and results include the actual scope."""

from pathlib import Path
import concurrent.futures
import hashlib
import json
import subprocess
import sys
import tempfile
import threading
import time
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


def check_admission(clients, server):
    for _ in range(128):
        clients.append(Client(server.port))
    assert b'PONG' == cmd(clients[-1], 'PING')
    for client in clients:
        client.close()


def open_mixed_clients(server, clients, idle):
    for i in range(32):
        client = Client(server.port)
        auth(client, 'load' + str(i), True)
        clients.append(client)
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


def record_failure(error, lock, failures, stop):
    with lock:
        failures.append(repr(error))
    stop.set()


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
        data.extend(download_read(client, ident, len(data)))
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


def measure_mixed_load(server, writer, transfer, baseline):
    peak = baseline
    start = time.monotonic()
    with concurrent.futures.ThreadPoolExecutor(max_workers=32) as pool:
        jobs = [pool.submit(writer, i) for i in range(24)] + [
            pool.submit(transfer, i) for i in range(24, 32)
        ]
        while any(not j.done() for j in jobs):
            peak = max(peak, rss(server.proc))
            time.sleep(1)
        for j in jobs:
            j.result()
    elapsed = time.monotonic() - start
    return peak, elapsed


def start_load_server(binary, directory, vault, options):
    return Server(
        binary, directory / 'notes', members=directory / 'members', vault=vault, options=options
    )


def check_restart(binary, directory, vault, options):
    server = start_load_server(binary, directory, vault, options)
    client = Client(server.port)
    try:
        auth(client, 'load0')
        assert rows(client, 'FIND ALL * load71')
    finally:
        client.close()
        server.close()


def run(binary, ctl, seconds, mode):
    binary, ctl = map(lambda x: str(Path(x).resolve()), (binary, ctl))
    with tempfile.TemporaryDirectory(prefix='mixed71-') as tmp:
        directory = Path(tmp)
        vault, options = prepare_vault(directory, ctl, mode)
        server = start_load_server(binary, directory, vault, options)
        clients = []
        idle = []
        failures = []
        stop = threading.Event()
        counts = dict(posts=0, mails=0, searches=0, uploads=0, downloads=0)
        lock = threading.Lock()
        try:
            check_admission(clients, server)
            clients = []
            open_mixed_clients(server, clients, idle)
            baseline = rss(server.proc)
            deadline = time.monotonic() + seconds

            def count(key):
                with lock:
                    counts[key] += 1

            def writer(i):
                client = clients[i]
                last = 0
                try:
                    while time.monotonic() < deadline and not stop.is_set():
                        last = post_and_search(client, i, last, count)
                except BaseException as error:
                    record_failure(error, lock, failures, stop)

            def transfer(i):
                # Release the registration socket before opening this owner's transfer socket.
                clients[i].close()
                client = None
                try:
                    client = LineConnector('127.0.0.1', server.port, 'load' + str(i), PASSWORD)
                    payload = bytes(range(256)) * 256
                    digest = hashlib.sha256(payload).hexdigest()
                    while time.monotonic() < deadline and not stop.is_set():
                        ident = upload_payload(client, i, payload, digest, count)
                        verify_download(client, ident, digest, count)
                        time.sleep(0.5)
                except BaseException as error:
                    record_failure(error, lock, failures, stop)
                finally:
                    if client:
                        client.close()

            peak, elapsed = measure_mixed_load(server, writer, transfer, baseline)
            report_load(failures, counts, peak, baseline, mode, elapsed)
        finally:
            stop.set()
            for client in clients + idle:
                client.close()
            server.close()
        check_restart(binary, directory, vault, options)
    print(
        'PASS mixed post/read/search/mail/upload/download, 128 connection admission, bounded memory and clean restart'
    )


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4])
