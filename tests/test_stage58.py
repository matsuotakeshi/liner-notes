"""Real sockets: receipts, online policies, private usage logs and crash recovery."""

import pathlib
import sys
import tempfile
import subprocess
import time
import hashlib
import os
import signal
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector, BinaryConnector, RemoteError


def cmd(c, text):
    c.send((text + '\n').encode())
    return c.line()


def rows(c, text, end=b'END NEXT'):
    c.send((text + '\n').encode())
    out = []
    while True:
        row = c.line()
        out.append(row)
        if row.startswith(end):
            return out


def stats(c, text='USERSTATS'):
    data = rows(c, text, b'END USERSTATS')[0].split()
    return int(data[3]), int(data[5])


def counts(c, ident=1):
    data = rows(c, f'FILESTATS {ident}')
    return int(next(x for x in data if x.startswith(b'DOWNLOADCOUNT ')).split()[2])


def denied(method):
    try:
        method()
    except RemoteError:
        return
    raise AssertionError('expected server denial')


def receive(c, ident):
    size, digest = c.begin_download(ident)
    data = bytearray()
    while len(data) < size:
        data.extend(c.read_download(ident, len(data)))
    assert len(data) == size and hashlib.sha256(data).hexdigest() == digest
    return c._downloads[ident]


def register_members(binary, board, users):
    server = Server(binary, board, members=users)
    for name in ('alice', 'bob', 'carol'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()


def prepare_vault(ctl, vault, data_dir):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    for name, data in [('payload', bytes(range(256)) * 8), ('empty', b'')]:
        path = data_dir / name
        path.write_bytes(data)
        subprocess.run(
            [ctl, 'import', str(vault), str(path), name, 'description'],
            check=True,
            capture_output=True,
        )


def check_private_commands(guest, bob):
    assert cmd(guest, 'USERLOG') == b'ERR login required'
    for text in (
        'USERLOG ALL',
        'USERSTATS 1',
        'BOARDINFO 1',
        'BOARDSET 2|1|all|member|bad|x',
        'BOARDLOG',
        'FILEBOARDSET -|member|member',
    ):
        assert cmd(bob, text) in (
            b'ERR admin required',
            b'ERR vault denied',
            b'ERR catalog syntax',
        ), text
    assert cmd(bob, 'FILEHISTORY') == b'ERR vault denied'


def check_login_counts(bob, guest):
    before = stats(bob)[0]
    time.sleep(1.05)
    assert stats(bob)[1] >= 1
    assert cmd(bob, 'LOGOUT') == b'LOGGED OUT'
    auth(bob, 'bob')
    assert stats(bob)[0] == before + 1
    # Failed login attempts and ADMIN checks must not count as logins.
    assert cmd(guest, 'LOGIN bob') == b'PASSWORD'
    assert cmd(guest, 'incorrect-password') == b'ERR authentication'
    assert stats(bob)[0] == before + 1


def check_online_board_changes(admin, bob):
    assert cmd(admin, 'BOARDSET 2|1|all|member|Second|Online description') == b'BOARD UPDATED 2'
    assert cmd(admin, 'BOARDSET 3|2|member|l5|Child|restricted') == b'BOARD UPDATED 3'
    assert cmd(admin, 'BOARDSET 2|3|all|member|Cycle|bad') == b'ERR catalog syntax'
    assert cmd(admin, 'BOARDSET 1|2|all|member|Root|bad') == b'ERR catalog syntax'
    assert b'Second|Online description' in cmd(admin, 'BOARDINFO 2')
    assert cmd(bob, 'BOARD 2').startswith(b'BOARD 2')
    article = post(bob, 'online article', 'kept')
    assert cmd(bob, 'POST denied-later') == b'EDIT end with . or /CANCEL'
    assert cmd(admin, 'BOARDSET 2|1|all|none|Read only|changed') == b'BOARD UPDATED 2'
    bob.send(b'body\n.\n')
    assert b'posting denied' in bob.line()
    # Clear retained draft if the denial kept the editor open.
    cmd(bob, '/CANCEL')
    history = rows(admin, 'BOARDLOG')
    assert sum(entry.startswith(b'BOARDCHANGE ') for entry in history) == 3
    return article


def check_vault_permissions(admin, bob):
    assert cmd(admin, 'FILEBOARDSET -|member|member') == b'FILEBOARD UPDATED'
    assert cmd(admin, 'FILEBOARDSET games|member|l5') == b'FILEBOARD UPDATED'
    assert cmd(admin, 'FILEBOARDINFO games') == b'FILEBOARDSETTING games|member|l5'
    assert (
        cmd(bob, 'FILEBOARDINFO games') == b'FILEBOARDSETTING games|member|l5'
    )  # readable board guide is member-visible


def check_partial_download(admin, bob_line, carol_line):
    bob_line.info(1)
    bob_line.read(1, 0)
    assert counts(admin) == 0
    size, digest = bob_line.begin_download(1)
    token = bob_line._downloads[1][0]
    denied(lambda: bob_line.complete_download(1))
    denied(
        lambda: carol_line.protocol.request(
            f'FILEDONE {token} {digest}', lambda v: v.startswith(b'DOWNLOADED ')
        )
    )
    denied(lambda: bob_line.read_download(1, 100))
    bob_line.read_download(1, 0)
    bob_line.abort_download(1)
    assert counts(admin) == 0


def retry_receipt(bob_line, token, digest):
    bob_line.protocol.request(f'FILEDONE {token} {digest}', lambda v: v == b'DOWNLOADED 1')


def check_completed_downloads(admin, bob_line):
    token, digest = receive(bob_line, 1)
    bob_line.complete_download(1)
    assert counts(admin) == 1
    retry_receipt(bob_line, token, digest)
    assert counts(admin) == 1
    receive(bob_line, 2)
    bob_line.complete_download(2)
    assert counts(admin, 2) == 1
    return token, digest


def check_vault_revocation(admin, bob, bob_line):
    assert cmd(admin, 'FILEBOARDSET -|none|none') == b'FILEBOARD UPDATED'
    denied(lambda: bob_line.begin_download(1))
    assert b'DOWNLOADCOUNT' not in b'\n'.join(rows(bob, 'FILESTATS'))
    assert cmd(admin, 'FILEBOARDSET -|member|member') == b'FILEBOARD UPDATED'
    assert b'legacy-member:2' in b'\n'.join(rows(admin, 'FILEHISTORY 1'))


def check_receipt_pages(admin, bob_line):
    # More than one page: stable cursors and + retain the selected file.
    for _ in range(9):
        receive(bob_line, 1)
        bob_line.complete_download(1)
    first = rows(admin, 'FILEHISTORY 1')
    second = rows(admin, '+')
    assert first[-1] != b'END NEXT 0' and second[-1] == b'END NEXT 0'
    assert counts(admin) == 11


def check_restart(binary, board, server_options, expected_logins, article, token, digest):
    server = Server(binary, board, **server_options)
    admin, bob = Client(server.port), Client(server.port)
    try:
        auth(admin, 'alice')
        auth(bob, 'bob')
        assert stats(bob)[0] == expected_logins + 1
        assert counts(admin) == 11
        assert b'Read only|changed' in cmd(admin, 'BOARDINFO 2')
        assert cmd(bob, 'BOARD 2').startswith(b'BOARD 2')
        assert cmd(bob, 'POST blocked') == b'ERR posting denied'
        bob.send(f'READ {article}\n'.encode())
        assert b'ARTICLE' in bob.line()
        # Receipt retry remains idempotent after restart.
        bob_line = LineConnector('127.0.0.1', server.port, 'bob', PASSWORD)
        try:
            retry_receipt(bob_line, token, digest)
        finally:
            bob_line.close()
        assert counts(admin) == 11
    finally:
        server.close(crash=True)
        admin.close()
        bob.close()


def check_crash_record(binary, board, server_options):
    server = Server(binary, board, **server_options)
    admin = Client(server.port)
    try:
        auth(admin, 'alice')
        data = b'\n'.join(rows(admin, 'USERLOG ALL'))
        assert b' X ' in data, data
    finally:
        admin.close()
        server.close()


def check_damaged_journals(binary, vault, admins, board, users):
    # Newly introduced journals reject damaged tails, preserving originals.
    for path in (
        pathlib.Path(str(board) + '.catalog'),
        pathlib.Path(str(users) + '.userlog'),
        vault / 'downloads.dat',
    ):
        original = path.read_bytes()
        path.write_bytes(original + b'broken')
        bad = path.read_bytes()
        args = [
            binary,
            '--vault-dir',
            str(vault),
            '--admins',
            str(admins),
            '0',
            str(board),
            str(users),
        ]
        result = subprocess.run(args, capture_output=True, timeout=8)
        assert result.returncode != 0 and b'LISTEN' not in result.stdout
        assert path.read_bytes() == bad
        path.write_bytes(original)


def check_userlog_write_failure(binary, resource):
    with tempfile.TemporaryDirectory(prefix='userlog-failure-') as directory:
        data_dir = pathlib.Path(directory)

        def limited():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (128, 128))

        server = Server(binary, data_dir / 'notes', members=data_dir / 'users', preexec_fn=limited)
        import socket

        client = socket.create_connection(('127.0.0.1', server.port), timeout=3)
        try:
            assert client.recv(100) == b''
        finally:
            client.close()
        assert server.proc.wait(timeout=5) != 0
        assert 'userlog:' in server.proc.stderr.read()
        path = data_dir / 'users.userlog'
        bad = path.read_bytes()
        assert len(bad) == 128
        check = subprocess.run(
            [binary, '0', str(data_dir / 'notes'), str(data_dir / 'users')],
            capture_output=True,
            timeout=8,
        )
        assert check.returncode and b'userlog:' in check.stderr and path.read_bytes() == bad


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='stage58-') as directory:
        data_dir = pathlib.Path(directory)
        board = data_dir / 'notes'
        users = data_dir / 'members'
        admins = data_dir / 'admins'
        vault = data_dir / 'vault'
        register_members(binary, board, users)
        admins.write_text('1\n')
        prepare_vault(ctl, vault, data_dir)
        server_options = dict(members=users, admins=admins, vault=vault, language='en')
        server = Server(binary, board, **server_options)
        admin, bob, guest = Client(server.port), Client(server.port), Client(server.port)
        bob_line = carol_line = binary_client = None
        try:
            auth(admin, 'alice')
            auth(bob, 'bob')
            check_private_commands(guest, bob)
            check_login_counts(bob, guest)
            article = check_online_board_changes(admin, bob)
            check_vault_permissions(admin, bob)
            bob_line = LineConnector('127.0.0.1', server.port, 'bob', PASSWORD)
            carol_line = LineConnector('127.0.0.1', server.port, 'carol', PASSWORD)
            check_partial_download(admin, bob_line, carol_line)
            token, digest = check_completed_downloads(admin, bob_line)
            binary_client = BinaryConnector('127.0.0.1', server.port, 'bob', PASSWORD)
            receive(binary_client, 1)
            binary_client.complete_download(1)
            binary_client.close()
            binary_client = None
            assert counts(admin) == 2
            check_vault_revocation(admin, bob, bob_line)
            check_receipt_pages(admin, bob_line)
            expected_logins = stats(bob)[0]
        finally:
            for client in (bob_line, carol_line, binary_client, admin, bob, guest):
                if client:
                    client.close()
            server.close()
        check_restart(binary, board, server_options, expected_logins, article, token, digest)
        check_crash_record(binary, board, server_options)
        check_damaged_journals(binary, vault, admins, board, users)
    if os.name == 'posix':
        import fault_io as resource

        check_userlog_write_failure(binary, resource)
    print(
        'PASS: download receipts/counts/idempotence/privacy/partial and binary paths; online board policies/ACL/draft recheck/restart; USERLOG privacy/login counts/usage/crash and corrupt-tail refusal'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
