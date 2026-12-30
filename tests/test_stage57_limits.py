"""Expanded account/board/file/line/connection limits, real persisted upper IDs."""

import pathlib
import sys
import tempfile
import subprocess
import struct
import hashlib
import socket
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_limits import checksum
from test_mail import send, read as mail_read
from test_talk import command
from test_members import PASSWORD

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "scripts"))
from transfer_connectors import MailConnector


def register_alice(binary, board, users):
    server = Server(binary, board, members=users)
    member = Client(server.port)
    try:
        auth(member, 'alice', True)
    finally:
        member.close()
        server.close()


def seed_accounts_and_boards(users, catalog, admins):
    raw = users.read_bytes()
    template = raw[8:136]
    rows = bytearray(raw[:8])
    for n in range(1, 10000):
        row = bytearray(template)
        struct.pack_into('<I', row, 4, n)
        row[8:40] = b'\0' * 32
        name = ('alice' if n == 1 else f'u{n:04d}').encode()
        row[8 : 8 + len(name)] = name
        checksum(row)
        rows += row
    users.write_bytes(rows)
    catalog.write_text(''.join(f'{n}|0|all|member|Board{n}\n' for n in range(1, 1025)))
    admins.write_text('9999\n')


def check_upper_account(member, alice):
    auth(member, 'u9999')
    auth(alice, 'alice')
    command(member, 'MEMBER 9999', b'MEMBER 9999')
    member.send(b'BOARD 1024\n')
    assert b'1024' in member.line()
    assert post(member, 'long-line', 'x' * 4096) == 1
    assert read(member, 1)[2] == 'x' * 4096 + '\r\n'
    command(member, 'SEEN 1', b'SEEN 1')
    assert send(member, 'alice', 'high-sender', 'body') == 1
    assert b'u9999' in mail_read(alice, 1)
    command(member, 'MAIL EXIT', b'MAIL CLOSED')
    command(member, 'LOCATION upper-account', b'PROFILE SAVED')
    member.send(b'PROFILEID 9999\n')
    out = []
    while True:
        row = member.line()
        out.append(row)
        if row == b'END PROFILE':
            break
    assert b'LOCATION upper-account' in out


def check_registration(server):
    client = Client(server.port)
    client.send(b'REGISTER overflow\n')
    client.line()
    client.send(b'password-long\n')
    assert client.line().startswith(b'LOGGED IN overflow')
    client.close()


def check_default_connections(server):
    clients = [Client(server.port) for _ in range(126)]
    for client in clients:
        client.send(b'PING\n')
        client.expect(b'PONG')
    excess = socket.create_connection(('127.0.0.1', server.port))
    excess.settimeout(2)
    assert excess.recv(1) == b''
    excess.close()
    for client in clients:
        client.close()


def check_member_and_connection_limits(binary, board, users, catalog, admins):
    server = Server(binary, board, members=users, catalog=catalog, admins=admins)
    member = Client(server.port)
    alice = Client(server.port)
    try:
        check_upper_account(member, alice)
        check_registration(server)
        check_default_connections(server)
    finally:
        member.close()
        alice.close()
        server.close()


def check_configured_connections(binary, work_dir):
    limits = work_dir / 'connections.conf'
    limits.write_text('connections=129\n')
    server = Server(binary, work_dir / 'configured-board', options=['--limits', str(limits)])
    clients = []
    try:
        for _ in range(129):
            clients.append(Client(server.port))
        clients[-1].send(b'WHO\n')
        clients[-1].expect(b'WHO 129')
        with socket.create_connection(('127.0.0.1', server.port), timeout=2) as excess:
            assert excess.recv(1) == b''
        # A refused socket never owns a slot or consumes a session ID.
        last_id = int(clients[-1].greeting.split()[1])
        clients[0].send(b'PING\nWHO\n')
        clients[0].expect(b'PONG')
        clients[0].expect(b'WHO 129')
        clients[-1].send(b'QUIT\n')
        clients[-1].expect(b'BYE')
        assert not clients[-1].buf and clients[-1].sock.recv(1) == b''
        clients.append(Client(server.port))
        assert clients[-1].greeting == f'RTBBS-PROBE {last_id + 1}'.encode()
        clients[-1].send(b'WHO\n')
        clients[-1].expect(b'WHO 129')
        clients[0].send(b'PING\n')
        clients[0].expect(b'PONG')
    finally:
        for client in clients:
            client.close()
        server.close()
    limits.write_text('connections=321\n')
    rejected = subprocess.run(
        [binary, '--limits', str(limits), '0'], capture_output=True, timeout=5
    )
    assert rejected.returncode == 2 and b'limits: invalid configuration' in rejected.stderr


def prepare_upper_file(ctl, vault, work_dir):
    # New maximum file ID survives loading, reads, delete and reload without reuse.
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    source = work_dir / 'tiny'
    source.write_bytes(b'x')
    subprocess.run(
        [ctl, 'import', str(vault), str(source), 'x', ''], check=True, capture_output=True
    )
    raw = (vault / 'index.dat').read_bytes()
    template = raw[8:648]
    rows = bytearray(raw[:8])
    for n in range(1, 2001):
        row = bytearray(template)
        struct.pack_into('<I', row, 4, n)
        row[608:] = hashlib.sha256(row[:608]).digest()
        rows += row
    (vault / 'index.dat').write_bytes(rows)
    (vault / '00002000.bin').write_bytes(b'x')
    out = subprocess.run(
        [ctl, 'export', str(vault), '2000', str(work_dir / 'exported')], capture_output=True
    )
    assert out.returncode == 0, out.stderr
    return source, rows


def prepare_private_attachments(users, ctl, rows):
    private = pathlib.Path(str(users) + '.mailfiles')
    subprocess.run([ctl, 'init', str(private)], check=True, capture_output=True)
    private_rows = bytearray(rows[:8])
    for n in range(1, 2001):
        row = bytearray(rows[8 + (n - 1) * 640 : 8 + n * 640])
        publisher = b'mail-member:9999'
        row[444:524] = b'\0' * 80
        row[444 : 444 + len(publisher)] = publisher
        struct.pack_into('<I', row, 524, len(publisher))
        row[608:] = hashlib.sha256(row[:608]).digest()
        private_rows += row
    (private / 'index.dat').write_bytes(private_rows)
    (private / '00002000.bin').write_bytes(b'x')


def check_upper_attachment(binary, board, users, catalog):
    server = Server(binary, board, members=users, catalog=catalog)
    member = Client(server.port)
    alice = Client(server.port)
    api = MailConnector('127.0.0.1', server.port, 'u9999', PASSWORD)
    recipient = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        auth(member, 'u9999')
        auth(alice, 'alice')
        assert api.info(2000) == (1, hashlib.sha256(b'x').hexdigest())
        command(member, 'MAIL SEND alice upper-attachment', b'MAIL EDIT')
        command(member, '/ATTACH 2000', b'MAIL ATTACHMENT 2000')
        member.send(b'body\n.\n')
        member.expect(b'MAIL SENT 2')
        assert recipient.read(2000, 0) == b'x'
        assert b'2000' in mail_read(alice, 2)
    finally:
        api.close()
        recipient.close()
        member.close()
        alice.close()
        server.close()


def check_deleted_id_not_reused(ctl, vault, source):
    subprocess.run(
        [ctl, 'delete', str(vault), '2000', 'CONFIRM'], check=True, capture_output=True
    )
    denied = subprocess.run(
        [ctl, 'import', str(vault), str(source), 'x', ''], capture_output=True
    )
    assert denied.returncode != 0


def check_physical_capacity(work_dir, ctl, source):
    # Physical capacity is reclaimed; exactly 256 MiB succeeds, one extra byte fails.
    large = work_dir / 'large'
    limit = 256 * 1024 * 1024
    with large.open('wb') as f:
        f.truncate(limit)
    store = work_dir / 'large-vault'
    subprocess.run([ctl, 'init', str(store)], check=True, capture_output=True)
    (store / 'limits.conf').write_text('max_bytes=268435456\n')
    out = subprocess.run(
        [ctl, 'import', str(store), str(large), 'large.bin', ''], capture_output=True
    )
    assert out.returncode == 0, out.stderr
    assert (store / '00000001.bin').stat().st_size == limit
    assert (
        subprocess.run(
            [ctl, 'import', str(store), str(source), 'over.bin', ''], capture_output=True
        ).returncode
        != 0
    )
    subprocess.run([ctl, 'delete', str(store), '1', 'CONFIRM'], check=True, capture_output=True)
    out = subprocess.run(
        [ctl, 'import', str(store), str(source), 'next.bin', ''], capture_output=True
    )
    assert out.returncode == 0 and out.stdout.startswith(b'2 '), out.stdout
    with large.open('ab') as f:
        f.write(b'x')
    assert (
        subprocess.run(
            [ctl, 'import', str(store), str(large), 'too-large', ''], capture_output=True
        ).returncode
        != 0
    )


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='stage57-limit-') as directory:
        work_dir = pathlib.Path(directory)
        board = work_dir / 'board'
        users = work_dir / 'users'
        vault = work_dir / 'vault'
        catalog = work_dir / 'catalog'
        admins = work_dir / 'admins'
        register_alice(binary, board, users)
        seed_accounts_and_boards(users, catalog, admins)
        check_member_and_connection_limits(binary, board, users, catalog, admins)
        check_configured_connections(binary, work_dir)
        source, rows = prepare_upper_file(ctl, vault, work_dir)
        prepare_private_attachments(users, ctl, rows)
        check_upper_attachment(binary, board, users, catalog)

        check_deleted_id_not_reused(ctl, vault, source)
        check_physical_capacity(work_dir, ctl, source)
    print(
        'PASS: member 9999, board 1024, 4096-byte input, 128 connections, file/attachment ID 2000, 256MiB file/capacity boundary and physical reclamation; monotonic IDs'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
