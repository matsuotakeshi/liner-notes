import pathlib
import tempfile
import sys
import time
import subprocess
import concurrent.futures
import hashlib
import os
import signal
import shutil
from test_runtime import Client, test_wait_timeout
from test_board import Server, post, read
from test_notes import page, navigate

PASSWORD = 'test-only-secret-8721'


def assert_password_record(row, subject, *, actor=None):
    """Check the member journal metadata without printing credential material."""
    assert len(row) == 128
    assert row[:1] == (b'P' if actor is None else b'Q')
    assert not any(row[1:4])
    assert int.from_bytes(row[4:8], 'little') == subject
    if actor is None:
        assert not any(row[8:40])
    else:
        assert int.from_bytes(row[8:12], 'little') == actor
        assert int.from_bytes(row[12:20], 'little') > 0
        assert not any(row[20:40])
    assert int.from_bytes(row[88:92], 'little') == 600000
    assert not any(row[92:124])


def auth(c, name, create=False, password=PASSWORD):
    c.sock.settimeout(test_wait_timeout('LINER_TEST_AUTH_TIMEOUT', 10))
    command = f'{"REGISTER" if create else "LOGIN"} {name}\n'.encode()
    c.send(command)
    reply = c.line()
    # Re-login after fast operations may still be inside the documented
    # one-second credential throttle. Raw throttle tests do not use auth().
    if reply == b'ERR try later':
        time.sleep(1.05)
        c.send(command)
        reply = c.line()
    assert reply == b'PASSWORD', reply
    c.send((password + '\n').encode())
    c.expect(f'LOGGED IN {name}'.encode())


def mark(c, id, seen=True):
    cmd = 'SEEN' if seen else 'UNSEEN'
    c.send(f'{cmd} {id}\n'.encode())
    c.expect(f'{cmd} {id}'.encode())


def unread(c, root=0):
    rows = []
    cursor = 0
    while True:
        h, r, cursor = page(c, f'UNREAD {root}' + (f' {cursor}' if cursor else ''))
        assert h.startswith(b'UNREAD ')
        rows += r
        if not cursor:
            return [int(x.split()[0][1:]) for x in rows]


def check_guest_commands(alice):
    alice.send(b'POST forbidden\n')
    alice.expect(b'ERR login required')
    alice.send(b'NEW\n')
    alice.expect(b'ERR login required')
    alice.send(b'NOTES UNREAD\n')
    alice.expect(b'ERR login required')


def post_thread_and_notes(alice, bob):
    for i in range(12):
        assert post(alice, f'note {i}', 'body') == i + 1
    assert post(bob, 'response', 'body', 1) == 13


def check_explicit_acknowledgement(alice, bob):
    assert unread(alice) == list(range(1, 14))
    read(alice, 10)  # reading alone never acknowledges delivery
    assert 10 in unread(alice)
    mark(alice, 10)
    assert 9 in unread(alice) and 10 not in unread(alice)
    assert 10 in unread(bob)
    mark(alice, 1)
    assert unread(alice, 1) == [13]
    assert unread(alice, 13) == [13]  # A reply selects its containing thread.
    navigate(alice, 'NEW 13', 13)
    assert unread(alice, 13) == [13]  # Selecting/reading does not acknowledge it.
    navigate(alice, 'NEW 1', 13)
    alice.send(b'SEEN\n')
    alice.expect(b'SEEN 13')
    alice.send(b'NEW 1\n')
    alice.expect(b'NO UNREAD')


def check_unread_indexes(alice, bob):
    header, rows, _ = page(alice, 'NOTES UNREAD')
    assert header == b'NOTES UNREAD 10' and rows[0].startswith(b'#2 ')
    _, rows, _ = page(alice, 'NOTES')
    assert rows[0].startswith(b'#1 ') and b' unread=0 ' in rows[0]
    header, rows, _ = page(bob, 'NOTES UNREAD')
    assert (
        header == b'NOTES UNREAD 12'
        and rows[0].startswith(b'#1 ')
        and b' unread=2 ' in rows[0]
    )
    mark(alice, 1, False)
    assert unread(alice, 1) == [1]


def read_reply_with_author(alice):
    alice.send(b'READ 13\n')
    assert b'AUTHOR bob' in alice.line()
    alice.line()
    body_length = int(alice.line().split()[1])
    while len(alice.buf) < body_length:
        alice.buf += alice.sock.recv(8192)
    alice.buf = alice.buf[body_length:]
    alice.expect(b'END')


def check_logged_out(alice):
    alice.send(b'LOGOUT\n')
    alice.expect(b'LOGGED OUT')
    alice.send(b'SEEN 2\n')
    alice.expect(b'ERR login required')


def check_wrong_password(alice):
    alice.send(b'LOGIN alice\n')
    alice.expect(b'PASSWORD')
    alice.send(b'incorrect-pass\n')
    alice.expect(b'ERR authentication')
    alice.send(b'POST forbidden\n')
    alice.expect(b'ERR login required')


def merge_read_markers(server, alice):
    def shared(article_id):
        client = Client(server.port)
        try:
            auth(client, 'alice')
            mark(client, article_id)
        finally:
            client.close()

    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(shared, [2, 3]))
    assert 2 not in unread(alice) and 3 not in unread(alice)
    print('PASS: two connections of same account merge read acknowledgements')


def check_live_sessions(binary, board, members):
    server = Server(binary, board, members=members)
    alice, bob = Client(server.port), Client(server.port)
    try:
        check_guest_commands(alice)
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        post_thread_and_notes(alice, bob)
        check_explicit_acknowledgement(alice, bob)
        check_unread_indexes(alice, bob)
        read_reply_with_author(alice)
        print(
            'PASS: member-only posting, authors, per-article unread holes, thread filter and explicit acknowledgement'
        )
        check_logged_out(alice)
        alice.close()
        alice = Client(server.port)
        check_wrong_password(alice)
        alice.close()
        alice = Client(server.port)
        auth(alice, 'alice')
        assert 10 not in unread(alice) and 13 not in unread(alice)
        print('PASS: logout, wrong password and reconnect preserve isolation')

        merge_read_markers(server, alice)
    finally:
        server.close(crash=True)
        alice.close()
        bob.close()


def check_stored_password(members):
    assert PASSWORD.encode() not in members.read_bytes()
    account = members.read_bytes()[8:136]
    assert (
        hashlib.pbkdf2_hmac('sha256', PASSWORD.encode(), account[40:56], 600000)
        == account[56:88]
    )


def check_restart(binary, board, members):
    server = Server(binary, board, members=members)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        assert unread(alice) == [1, 4, 5, 6, 7, 8, 9, 11, 12]
        assert unread(bob) == list(range(1, 14))
    finally:
        alice.close()
        bob.close()
        server.close()
    print(
        'PASS: forced restart restores accounts and independent read sets; no plaintext password stored'
    )


def check_truncated_journal(binary, board, members, path):
    raw = members.read_bytes()
    broken = path / 'broken.dat'
    broken.write_bytes(raw[:-5])
    result = subprocess.run([binary, '0', str(board), str(broken)], capture_output=True, timeout=10)
    assert result.returncode and b'members:' in result.stderr and broken.read_bytes() == raw[:-5]
    print('PASS: truncated member journal rejected without alteration')


def check_short_write(binary, board, members, path):
    import fault_io as resource

    failed_board = path / 'failure-board.dat'
    failed_members = path / 'failure-members.dat'
    shutil.copyfile(board, failed_board)
    shutil.copyfile(members, failed_members)
    limit = failed_members.stat().st_size + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary,
        failed_board,
        members=failed_members,
        preexec_fn=size_limit,
        options=["--user-log", "-"],
    )
    client = Client(server.port)
    try:
        auth(client, 'alice')
        client.send(b'SEEN 1\n')
        client.expect(b'ERR read-state storage')
        client.send(b'UNREAD\n')
        client.expect(b'ERR member storage unavailable')
        client.send(b'PING\n')
        client.expect(b'PONG')
        client.send(b'SEEN 4\n')
        client.expect(b'ERR member storage unavailable')
    finally:
        client.close()
        server.close()
    assert failed_members.stat().st_size == limit
    print('PASS: OS short-write in read journal does not acknowledge or mark article seen')


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='members-') as directory:
        path = pathlib.Path(directory)
        board = path / 'board.dat'
        members = path / 'members.dat'
        check_live_sessions(binary, board, members)
        check_stored_password(members)
        check_restart(binary, board, members)
        check_truncated_journal(binary, board, members, path)
        if os.name == 'posix':
            check_short_write(binary, board, members, path)


if __name__ == '__main__':
    run(sys.argv[1])
