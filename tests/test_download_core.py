"""Download services over RAW sockets, legacy files and authoritative SQLite."""

from contextlib import closing, ExitStack
from pathlib import Path
import base64
import hashlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def expect(c, text, expected):
    got = cmd(c, text)
    assert got == expected, (text, got, expected)


def opened(c):
    result = cmd(c, 'FILEOPEN 1').split()
    assert result[0] == b'DOWNLOAD', result
    return result[1].decode(), int(result[2]), result[3].decode()


def fetch(c, token, offset):
    result = cmd(c, f'FILEFETCH {token} {offset}').split()
    assert result[0] == b'DOWNLOADDATA' and int(result[1]) == offset, result
    data = b'' if result[3] == b'-' else base64.b64decode(result[3], validate=True)
    assert len(data) == int(result[2])
    return data


def complete(c, payload):
    token, size, digest = opened(c)
    assert size == len(payload)
    data = bytearray()
    while len(data) < size:
        data.extend(fetch(c, token, len(data)))
    assert data == payload and hashlib.sha256(data).hexdigest() == digest
    expect(c, f'FILEDONE {token} {digest}', b'DOWNLOADED 1')
    return token, digest


def count(c):
    result = rows(c, 'FILESTATS 1')
    return int(next(x for x in result if x.startswith(b'DOWNLOADCOUNT 1 ')).split()[2])


def import_payload(ctl, vault, root):
    payload = bytes(range(256)) * 8 + b'last'
    source = root / 'payload.bin'
    source.write_bytes(payload)
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    subprocess.run(
        [ctl, 'import', str(vault), str(source), 'payload.bin', 'download fixture'],
        check=True,
        capture_output=True,
    )
    return payload


def register_members(start, admins):
    with (
        closing(start()) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
    ):
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    admins.write_text('1\n', encoding='ascii')


def check_aborted_download(alice, bob, payload):
    expect(bob, 'FILEHISTORY', b'ERR vault denied')
    token, size, digest = opened(bob)
    expect(alice, f'FILEFETCH {token} 0', b'ERR download ticket')
    expect(bob, f'FILEFETCH {token} 1', b'ERR vault syntax')
    expect(bob, f'FILEDONE {token} {digest}', b'ERR vault syntax')
    assert fetch(bob, token, 0) == payload[:768]
    expect(alice, 'FILEBOARDSET -|none|none', b'FILEBOARD UPDATED')
    # vault_info conceals files outside the current board ACL as NOT_FOUND.
    expect(bob, f'FILEFETCH {token} 768', b'ERR no file')
    expect(alice, 'FILEBOARDSET -|member|member', b'FILEBOARD UPDATED')
    expect(bob, f'FILEABORT {token}', b'DOWNLOAD ABORTED')
    expect(bob, f'FILEABORT {token}', b'DOWNLOAD ABORTED')
    assert count(alice) == 0


def check_replayed_completion(alice, bob, token, digest):
    expect(bob, f'FILEDONE {token} {digest}', b'DOWNLOADED 1')
    assert count(alice) == 1


def check_ticket_lifetime(start, payload):
    with closing(start()) as server, ExitStack() as stack:
        alice = stack.enter_context(closing(Client(server.port)))
        bob = stack.enter_context(closing(Client(server.port)))
        auth(alice, 'alice')
        auth(bob, 'bob')
        check_aborted_download(alice, bob, payload)
        token, digest = complete(bob, payload)
        check_replayed_completion(alice, bob, token, digest)
    return token, digest


def check_history_pages(alice, bob, payload):
    # Multiple pages before applying a per-board retention limit.
    for _ in range(9):
        complete(bob, payload)
    first = rows(alice, 'FILEHISTORY 1')
    cursor = int(first[-1].split()[-1])
    assert cursor and sum(x.startswith(b'DOWNLOADROW ') for x in first) == 8
    rest = rows(alice, f'FILEHISTORY 1 {cursor}')
    assert sum(x.startswith(b'DOWNLOADROW ') for x in rest) == 2
    assert all(
        b' legacy-member:2 ' in x and x.endswith(b' LINE')
        for x in first + rest
        if x.startswith(b'DOWNLOADROW ')
    )


def check_retained_counts(alice):
    assert count(alice) == 10
    assert sum(x.startswith(b'DOWNLOADROW ') for x in rows(alice, 'FILEHISTORY 1')) == 2


def check_pruning(alice, bob, token, digest):
    expect(alice, 'FILEBOARDOPTIONS -|BOARD 0 2', b'FILEBOARD UPDATED')
    assert count(alice) == 10
    # Explicitly reapplying the saved options must preserve the total.
    expect(alice, 'FILEBOARDOPTIONS -|BOARD 0 2', b'FILEBOARD UPDATED')
    check_retained_counts(alice)
    # Pruned receipts no longer serve as duplicate-acknowledgement tokens.
    expect(bob, f'FILEDONE {token} {digest}', b'ERR download ticket')


def check_history_after_restart(start, payload, token, digest):
    with (
        closing(start()) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
    ):
        auth(alice, 'alice')
        auth(bob, 'bob')
        check_replayed_completion(alice, bob, token, digest)
        check_history_pages(alice, bob, payload)
        check_pruning(alice, bob, token, digest)


def check_retention_after_restart(start):
    with closing(start()) as server, closing(Client(server.port)) as alice:
        auth(alice, 'alice')
        check_retained_counts(alice)


def run(binary, ctl, sqlite):
    with tempfile.TemporaryDirectory(prefix='download-core-') as directory:
        root = Path(directory)
        vault = root / 'vault'
        admins = root / 'admins'
        payload = import_payload(ctl, vault, root)

        def start():
            return Server(
                binary,
                root / 'notes',
                members=root / 'members',
                vault=vault,
                language='en',
                admins=admins if admins.exists() else None,
                options=['--database', str(root / 'authoritative.sqlite')] if sqlite else [],
            )

        register_members(start, admins)
        token, digest = check_ticket_lifetime(start, payload)
        check_history_after_restart(start, payload, token, digest)
        check_retention_after_restart(start)
    print(
        'PASS: download sockets, ACL changes, abort/completion/replay, history continuation/retention/restart; '
        + ('SQLite' if sqlite else 'journals')
    )


if __name__ == '__main__':
    binary, ctl = map(lambda s: str(Path(s).resolve()), sys.argv[1:3])
    for sqlite in (False, True):
        run(binary, ctl, sqlite)
