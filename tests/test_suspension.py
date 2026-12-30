"""Account lifecycle: persistent suspension, all sessions revoked, safe restore."""

import os
import pathlib
import signal
import struct
import subprocess
import sys
import tempfile
from test_runtime import Client
from test_board import Server, post, read
from test_members import auth, unread, PASSWORD
from test_notes import page
from test_moderation import expect, checksum
from test_telnet import Client as TelnetClient


def closed(c):
    output = c.buf
    c.buf = b''
    try:
        while True:
            data = c.sock.recv(8192)
            if not data:
                break
            output += data
    except ConnectionResetError:
        pass
    assert b'ERR session revoked' in output, output
    return output


def seed_members_and_post(binary, board, users):
    bbs = Server(binary, board, members=users)
    alice, bob = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        assert post(bob, 'Before suspension', 'Body retained') == 1
        for i in range(3, 11):
            other_session = Client(bbs.port)
            try:
                auth(other_session, f'user{i}', True)
            finally:
                other_session.close()
    finally:
        alice.close()
        bob.close()
        bbs.close()


def check_member_access(alice, bob, guest, journal):
    initial = journal.read_bytes()
    for client in (bob, guest):
        for cmd in ['MEMBERS', 'MEMBER 2', 'SUSPEND 2', 'RESUME 2']:
            expect(client, cmd, 'ERR admin required')
    h, rows, next_id = page(alice, 'MEMBERS')
    assert h == b'MEMBERS' and len(rows) == 8 and next_id == 9
    _, tail, last = page(alice, f'MEMBERS {next_id}')
    assert len(tail) == 2 and last == 0
    expect(alice, 'MEMBER 2', 'MEMBER 2 bob active')
    for id in [1, 3]:
        expect(alice, f'SUSPEND {id}', 'ERR protected member')
        expect(alice, f'RESUME {id}', 'ERR protected member')
    expect(alice, 'SUSPEND 999', 'ERR no member')
    expect(alice, 'SUSPEND 1000000', 'ERR member number')
    assert journal.read_bytes() == initial


def check_resume_revokes_old_sessions(alice, bob, other_session, waiting_session, journal):
    expect(bob, 'POST unfinished', 'EDIT end with . or /CANCEL')
    bob.send(b'draft before suspension\n')
    expect(waiting_session, 'WAIT 5000', 'WAITING')
    expect(alice, 'SUSPEND 2', 'SUSPENDED 2')
    expect(alice, 'MEMBER 2', 'MEMBER 2 bob suspended')
    size = journal.stat().st_size
    suspended = journal.read_bytes()
    expect(alice, 'SUSPEND 2', 'SUSPENDED 2')
    assert journal.stat().st_size == size
    assert journal.read_bytes() == suspended
    # Resume BEFORE the victims read: old sessions must not come back.
    expect(alice, 'RESUME 2', 'RESUMED 2')
    resumed_size = journal.stat().st_size
    resumed = journal.read_bytes()
    expect(alice, 'RESUME 2', 'RESUMED 2')
    assert journal.stat().st_size == resumed_size
    assert journal.read_bytes() == resumed
    for victim in [bob, other_session, waiting_session]:
        output = closed(victim)
        assert b'SAVED' not in output and b'AWAKE' not in output


def check_live_suspension(binary, board, users, admins, journal):
    bbs = Server(binary, board, members=users, admins=admins)
    alice, bob, other_session, waiting_session, guest = (
        Client(bbs.port),
        Client(bbs.port),
        Client(bbs.port),
        Client(bbs.port),
        Client(bbs.port),
    )
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        auth(other_session, 'bob')
        auth(waiting_session, 'bob')
        check_member_access(alice, bob, guest, journal)
        check_resume_revokes_old_sessions(alice, bob, other_session, waiting_session, journal)
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        assert read(bob, 1)[1:] == ('Before suspension', 'Body retained\r\n') and unread(bob) == [1]
        assert post(bob, 'After resume', 'Restored access') == 2
        expect(alice, 'SUSPEND 2', 'SUSPENDED 2')
        closed(bob)
        guest.send(b'LOGIN bob\n')
        guest.expect(b'PASSWORD')
        guest.send((PASSWORD + '\n').encode())
        guest.expect(b'ERR authentication')
        expect(guest, 'ACCOUNT', 'ERR login required')
        guest.close()
        guest = Client(bbs.port)
        expect(guest, 'REGISTER bob\n' + PASSWORD, 'PASSWORD')
        guest.expect(b'ERR authentication')
        print(
            'PASS: admin-only listing/status/suspend/resume, protected admins, pagination and idempotent operations'
        )
        print(
            'PASS: all logged-in sessions including drafts/timers close; immediate resume does not revive them'
        )
        print(
            'PASS: new login required after resume; suspension does not delete posts or read state'
        )
    finally:
        bbs.close(crash=True)
        for client in [alice, bob, other_session, waiting_session, guest]:
            client.close()


def check_suspension_after_crash(binary, board, users, admins):
    bbs = Server(binary, board, members=users, admins=admins)
    alice, bob = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice')
        expect(alice, 'MEMBER 2', 'MEMBER 2 bob suspended')
        bob.send(b'LOGIN bob\n' + PASSWORD.encode() + b'\n')
        bob.expect(b'PASSWORD')
        bob.expect(b'ERR authentication')
        expect(alice, 'RESUME 2', 'RESUMED 2')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        assert unread(bob) == [1, 2]
        expect(alice, 'SUSPEND 2', 'SUSPENDED 2')
        closed(bob)
    finally:
        alice.close()
        bob.close()
        bbs.close()
    print(
        'PASS: forced restart retains suspension; existing password and unread holes survive restore'
    )


def check_suspension_journal(journal):
    raw = journal.read_bytes()
    seen = 0
    for offset in range(8, len(raw), 32):
        row = raw[offset : offset + 32]
        if row[0] == ord('S'):
            seen += 1
            assert struct.unpack_from('<I', row, 8)[0] == 2
            assert (
                struct.unpack_from('<I', row, 12)[0] == 0
                and struct.unpack_from('<I', row, 16)[0] == 1
            )
            assert struct.unpack_from('<Q', row, 20)[0] > 0 and row[28:] == checksum(row)
    assert seen == 5
    return raw


def check_rejected_restarts(binary, board, users, admins, journal, raw):
    # A new admin config cannot silently elevate a still-suspended account.
    admins.write_text('1\n2\n')
    result = subprocess.run(
        [binary, '--admins', str(admins), '0', str(board), str(users)],
        capture_output=True,
        timeout=10,
    )
    assert result.returncode and b'moderation:' in result.stderr and journal.read_bytes() == raw
    admins.write_text('1\n3\n')
    for pos, value in [(8, 999), (12, 1), (16, 2)]:
        bad = bytearray(raw)
        row = bytearray(bad[-32:])
        struct.pack_into('<I', row, pos, value)
        row[28:] = checksum(row)
        bad[-32:] = row
        journal.write_bytes(bad)
        result = subprocess.run(
            [binary, '--admins', str(admins), '0', str(board), str(users)],
            capture_output=True,
            timeout=10,
        )
        assert (
            result.returncode
            and b'moderation:' in result.stderr
            and journal.read_bytes() == bad
        )
    journal.write_bytes(raw)


def check_telnet_suspension(binary, board, users, admins):
    # Menu and Telnet use the same session revocation path.
    bbs = Server(
        binary, board, members=users, admins=admins, menu=True, telnet=True, language='en'
    )
    alice, bob = TelnetClient(bbs.port), TelnetClient(bbs.port)
    try:
        alice.until()
        bob.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        assert b'Members' in alice.cmd('MEMBERS')
        assert b'user9' in alice.cmd('+')
        assert b'Active' in alice.cmd('9')
        alice.cmd('RESUME 2')
        bob.cmd('LOGIN bob', b'> ')
        bob.cmd(PASSWORD)
        alice.cmd('LANG ja')
        assert '利用停止'.encode() in alice.cmd('SUSPEND 2')
        assert b'connection is closing' in bob.until(b'connection is closing')
        assert '利用停止'.encode() in alice.cmd('MEMBER 2')
        assert '解除'.encode() in alice.cmd('RESUME 2')
    finally:
        alice.close()
        bob.close()
        bbs.close()
    print('PASS: English/Japanese member management and Telnet victim notification/closure')


def check_suspend_short_write(binary, board, users, admins, journal, snapshot):
    original_users = users.read_bytes()  # after the earlier UI preference saves
    import fault_io as resource

    limit = journal.stat().st_size + 16

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    bbs = Server(
        binary,
        board,
        members=users,
        admins=admins,
        preexec_fn=size_limit,
        options=["--user-log", "-"],
    )
    alice, bob, guest = Client(bbs.port), Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        expect(alice, 'SUSPEND 2', 'ERR moderation storage uncertain')
        expect(bob, 'READ 1', 'ERR moderation storage unavailable')
        guest.send(b'LOGIN bob\n' + PASSWORD.encode() + b'\n')
        guest.expect(b'PASSWORD')
        guest.expect(b'ERR moderation storage unavailable')
        expect(bob, 'PING', 'PONG')
    finally:
        alice.close()
        bob.close()
        guest.close()
        bbs.close()
    assert (
        journal.stat().st_size == limit
        and board.read_bytes() == snapshot
        and users.read_bytes() == original_users
    )
    result = subprocess.run(
        [binary, '0', str(board), str(users)], capture_output=True, timeout=10
    )
    assert result.returncode and b'moderation:' in result.stderr
    print(
        'PASS: OS short-write cannot acknowledge suspension; board access and new logins fail closed, corrupt restart refused'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='suspension-') as d:
        root = pathlib.Path(d)
        board = root / 'board'
        users = root / 'users'
        admins = root / 'admins'
        journal = root / 'board.moderation'
        seed_members_and_post(binary, board, users)
        admins.write_text('1\n3\n')
        original_board = board.read_bytes()
        original_users = users.read_bytes()
        check_live_suspension(binary, board, users, admins, journal)
        snapshot = board.read_bytes()
        assert snapshot.startswith(original_board)
        assert users.read_bytes() == original_users  # Suspension has a separate audit journal.
        check_suspension_after_crash(binary, board, users, admins)
        raw = check_suspension_journal(journal)
        check_rejected_restarts(binary, board, users, admins, journal, raw)
        print(
            'PASS: account audit actor/time/target validated; malformed records and suspended-admin config rejected unchanged'
        )
        check_telnet_suspension(binary, board, users, admins)
        if os.name == 'posix':
            check_suspend_short_write(binary, board, users, admins, journal, snapshot)


if __name__ == '__main__':
    run(sys.argv[1])
