"""Real maximum member-ID load with SQLite eviction and permanently reserved IDs."""

import sys
import os
import json
import tempfile
import subprocess
import time
from pathlib import Path
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd
from test_stage63_memory import rss


def prepare_maximum_accounts(binary, generator, station):
    server = Server(binary, station / 'notes', members=station / 'seed')
    client = Client(server.port)
    try:
        auth(client, 'alice', True)
        baseline = rss(server.proc)
    finally:
        client.close()
        server.close()
    subprocess.run(
        [generator, str(station / 'seed'), str(station / 'members'), '999999'], check=True
    )
    (station / 'admins').write_text('1\n')
    return baseline


def check_board_and_retirement(client, admin):
    assert cmd(client, 'ACCOUNT') == b'ACCOUNT 999999 u999999'
    assert cmd(admin, 'BOARDSET 1024|1|member|member|Highest|last') == b'BOARD UPDATED 1024'
    assert cmd(client, 'BOARD 1024').startswith(b'BOARD 1024')
    assert post(client, 'last-author', 'body') == 1
    assert read(client, 1)[2] == 'body\r\n'
    assert cmd(client, 'SEEN 1') == b'SEEN 1'
    assert cmd(client, 'PROFILESET MACHINE FreeBSD') == b'PROFILE SAVED'
    assert cmd(client, 'RETIRE CONFIRM').startswith((b'MEMBER REMOVED', b'ERR session revoked'))


def start_populated_server(binary, station):
    return Server(binary, station / 'notes', members=station / 'members', admins=station / 'admins')


def check_last_member(binary, station, baseline):
    server = start_populated_server(binary, station)
    admin = Client(server.port)
    client = Client(server.port)
    try:
        auth(admin, 'alice')
        auth(client, 'u999999')
        loaded = rss(server.proc)
        assert loaded - baseline < 64 * 1024 * 1024, (baseline, loaded)
        check_board_and_retirement(client, admin)
        client.close()
        client = Client(server.port)
        assert cmd(client, 'REGISTER next') == b'PASSWORD'
        assert cmd(client, PASSWORD) == b'ERR authentication'
    finally:
        admin.close()
        client.close()
        server.close()
    return loaded


def check_preserved_post(binary, station):
    server = start_populated_server(binary, station)
    admin = Client(server.port)
    try:
        auth(admin, 'alice')
        assert cmd(admin, 'BOARD 1024').startswith(b'BOARD 1024')
        assert read(admin, 1)[2] == 'body\r\n'
        assert cmd(admin, 'MEMBER 999999').startswith(b'MEMBER')
    finally:
        admin.close()
        server.close()


def run(binary, generator):
    binary, generator = [str(Path(x).resolve()) for x in (binary, generator)]
    os.environ['LINER_TEST_START_TIMEOUT'] = '180'
    with tempfile.TemporaryDirectory(prefix='stage64-million-') as tmp:
        station = Path(tmp)
        baseline = prepare_maximum_accounts(binary, generator, station)
        started = time.monotonic()
        loaded = check_last_member(binary, station, baseline)
        check_preserved_post(binary, station)
        print(
            json.dumps(
                dict(
                    members=999999,
                    baseline_rss=baseline,
                    loaded_rss=loaded,
                    growth=loaded - baseline,
                    elapsed_seconds=round(time.monotonic() - started, 2),
                )
            )
        )
    print(
        'PASS stage64 member 999999, board 1024, SQLite eviction, high-ID post/seen/profile/retirement, reserved capacity and restart'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
