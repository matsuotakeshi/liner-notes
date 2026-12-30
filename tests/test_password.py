"""Password changes through real sessions, durable storage and secret Telnet input."""

from contextlib import ExitStack, closing
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time
from test_runtime import Client
from test_board import Server, post, read
from test_members import assert_password_record, auth, mark, unread, PASSWORD
from test_moderation import expect
from test_telnet import Client as TelnetClient

NEW = 'replacement-secret-9382'


def change(c, old, new=NEW, confirm=None, result='PASSWORD CHANGED'):
    time.sleep(1.05)
    expect(c, 'PASSWD', 'CURRENT PASSWORD')
    expect(c, old, 'NEW PASSWORD')
    expect(c, new, 'CONFIRM PASSWORD')
    expect(c, new if confirm is None else confirm, result)


def peer_epochs(binary):
    """Keep the password owner and unrelated traffic across a hole in the slot table."""
    with tempfile.TemporaryDirectory(prefix='password-peers-') as directory, ExitStack() as stack:
        root = pathlib.Path(directory)
        server = stack.enter_context(
            closing(Server(binary, root / 'board', members=root / 'users'))
        )
        first, gap, owner, other, last = [
            stack.enter_context(closing(Client(server.port))) for _ in range(5)
        ]
        auth(first, 'alice', True)
        auth(owner, 'alice')
        auth(other, 'bob', True)
        auth(last, 'alice')
        gap.quit()
        other.send(b'PING\nACC')
        other.expect(b'PONG')
        change(owner, PASSWORD)
        for peer in (first, last):
            peer.expect(b'ERR session revoked')
            assert peer.sock.recv(1) == b''
        expect(owner, 'ACCOUNT', 'ACCOUNT 1 alice')
        other.send(b'OUNT\n')
        other.expect(b'ACCOUNT 2 bob')
    print('PASS: password change revokes both peers and preserves unrelated input')


def check_rejected_changes(owner, peer, users):
    unchanged_size = users.stat().st_size
    change(owner, 'incorrect-current', result='ERR password change')
    assert users.stat().st_size == unchanged_size
    expect(peer, 'ACCOUNT', 'ACCOUNT 1 alice')
    change(owner, PASSWORD, confirm='different-confirmation', result='ERR password mismatch')
    time.sleep(1.05)
    expect(owner, 'PASSWD', 'CURRENT PASSWORD')
    expect(owner, PASSWORD, 'NEW PASSWORD')
    expect(owner, PASSWORD, 'ERR password unchanged')
    for mode in range(3):
        time.sleep(1.05)
        expect(owner, 'PASSWD', 'CURRENT PASSWORD')
        if mode >= 1:
            expect(owner, PASSWORD, 'NEW PASSWORD')
        if mode >= 2:
            expect(owner, NEW, 'CONFIRM PASSWORD')
        expect(owner, '/CANCEL', 'CANCELLED')
    time.sleep(1.05)
    expect(owner, 'PASSWD', 'CURRENT PASSWORD')
    expect(owner, 'short', 'ERR password 8..128 bytes')


def check_draft_revocation(owner, peer):
    # Another session in a draft is revoked after the commit.
    expect(peer, 'POST unfinished', 'EDIT end with . or /CANCEL')
    change(owner, PASSWORD)
    peer.expect(b'ERR session revoked')
    assert peer.sock.recv(1) == b''
    expect(owner, 'ACCOUNT', 'ACCOUNT 1 alice')
    assert unread(owner) == []
    assert read(owner, 1)[2] == 'kept body\r\n'


def check_password_sessions(binary, board, users):
    server = Server(binary, board, members=users)
    owner, peer, visitor = Client(server.port), Client(server.port), Client(server.port)
    try:
        expect(visitor, 'PASSWD', 'ERR login required')
        auth(owner, 'alice', True)
        auth(peer, 'alice')
        assert post(owner, 'kept note', 'kept body') == 1
        mark(owner, 1)
        check_rejected_changes(owner, peer, users)
        check_draft_revocation(owner, peer)
        visitor.send(b'LOGIN alice\n' + PASSWORD.encode() + b'\n')
        visitor.expect(b'PASSWORD')
        visitor.expect(b'ERR authentication')
        visitor.close()
        visitor = Client(server.port)
        auth(visitor, 'alice', password=NEW)
    finally:
        owner.close()
        peer.close()
        visitor.close()
        server.close()


def check_password_records(board, users):
    raw = users.read_bytes()
    original_board = board.read_bytes()
    assert PASSWORD.encode() not in raw and NEW.encode() not in raw
    records = [raw[n : n + 128] for n in range(8, len(raw), 128)]
    assert sum(row[0] == ord('P') for row in records) == 1
    changed = next(row for row in records if row[0] == ord('P'))
    assert_password_record(changed, 1)
    assert changed[40:56] != records[0][40:56]
    assert records[-1][40:56] != records[0][40:56]
    return original_board


def check_replay_and_max_length(binary, board, users):
    server = Server(binary, board, members=users)
    owner = Client(server.port)
    try:
        auth(owner, 'alice', password=NEW)
        assert unread(owner) == []
        change(owner, NEW, 'x' * 128)
    finally:
        owner.close()
        server.close()


def check_telnet_change(binary, board, users):
    # Real Telnet negotiation and echo suppression for all three input stages.
    server = Server(binary, board, members=users, menu=True, telnet=True, language='en')
    owner = TelnetClient(server.port)
    try:
        owner.until()
        owner.cmd('LOGIN alice', b'> ')
        owner.cmd('x' * 128)
        time.sleep(1.05)
        assert b'current password' in owner.cmd('PASSWD', b'> ')
        out = owner.cmd('x' * 128, b'> ')
        assert b'x' * 128 not in out and b'new password' in out
        out = owner.cmd(NEW, b'> ')
        assert NEW.encode() not in out and b'again' in out
        out = owner.cmd(NEW)
        assert NEW.encode() not in out and b'Password changed' in out
        owner.cmd('LANG ja')
        time.sleep(1.05)
        assert '現在のパスワード'.encode() in owner.cmd('PASSWD', b'> ')
        assert '新しいパスワード'.encode() in owner.cmd(NEW, b'> ')
        owner.cmd(PASSWORD, b'> ')
        assert 'パスワードを変更しました'.encode() in owner.cmd(PASSWORD)
    finally:
        owner.close()
        server.close()


def restart_incomplete(binary, board, users):
    result = subprocess.run(
        [binary, '0', str(board), str(users)], capture_output=True, timeout=10
    )
    return result


def check_truncated_record(binary, board, users, raw):
    users.write_bytes(raw[:-1])
    result = restart_incomplete(binary, board, users)
    assert result.returncode and users.read_bytes() == raw[:-1]
    users.write_bytes(raw)


def check_short_write(binary, board, users, raw, original_board):
    import fault_io as resource

    limit = len(raw) + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary, board, members=users, preexec_fn=size_limit, options=["--user-log", "-"]
    )
    owner, visitor = Client(server.port), Client(server.port)
    try:
        auth(owner, 'alice')
        change(owner, PASSWORD, result='ERR member storage unavailable')
        expect(owner, 'READ 1', 'ERR member storage unavailable')
        visitor.send(b'LOGIN alice\n' + PASSWORD.encode() + b'\n')
        visitor.expect(b'PASSWORD')
        visitor.expect(b'ERR member storage unavailable')
        expect(owner, 'PING', 'PONG')
    finally:
        owner.close()
        visitor.close()
        server.close()
    assert users.stat().st_size == limit and board.read_bytes() == original_board
    result = restart_incomplete(binary, board, users)
    assert result.returncode and users.stat().st_size == limit
    print(
        'PASS: OS short-write never acknowledges change; further board/auth access fails closed; truncated restart refused'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    peer_epochs(binary)
    with tempfile.TemporaryDirectory(prefix='password-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        users = directory / 'users'
        check_password_sessions(binary, board, users)
        original_board = check_password_records(board, users)
        print(
            'PASS: current-password check, confirmation, cancel at every step, length and unchanged rejection, one durable salted change'
        )
        print(
            'PASS: peer draft revoked, initiating session remains valid, old login rejected, new login works, posts/read state preserved'
        )
        check_replay_and_max_length(binary, board, users)
        print('PASS: restart replays credential replacement; 128-byte password accepted')
        check_telnet_change(binary, board, users)
        assert board.read_bytes() == original_board
        raw = users.read_bytes()
        print(
            'PASS: Japanese/English Telnet prompts and secret input, repeated changes preserve journal and article data'
        )
        check_truncated_record(binary, board, users, raw)
        if os.name == 'posix':
            check_short_write(binary, board, users, raw, original_board)
        print('PASS: truncated password journal rejected without rewriting it')


if __name__ == '__main__':
    run(sys.argv[1])
