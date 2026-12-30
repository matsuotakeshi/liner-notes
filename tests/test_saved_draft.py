import pathlib
import sys
import tempfile
import subprocess
import os
import signal
import struct
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD, unread
from test_moderation import expect
from test_preview import preview
from test_telnet import Client as TelnetClient


def records(raw):
    offset = 8
    while offset < len(raw):
        size = 1152 if raw[offset] == ord('D') else 128
        yield offset, raw[offset : offset + size]
        offset += size
    assert offset == len(raw)


def register_members(binary, board, users):
    server = Server(binary, board, members=users)
    alice, other_session = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(other_session, 'bob', True)
    finally:
        alice.close()
        other_session.close()
        server.close()


def check_revision_conflict(binary, board, args):
    server = Server(binary, board, **args)
    alice, other_session, guest = Client(server.port), Client(server.port), Client(server.port)
    try:
        expect(guest, 'RESUME', 'ERR login required')
        auth(alice, 'alice')
        auth(other_session, 'alice')
        expect(alice, 'DRAFT', 'DRAFT NONE')
        expect(alice, 'RESUME', 'DRAFT NONE')
        expect(alice, 'BOARD 2', 'BOARD 2 Private')
        assert post(alice, 'parent', 'body') == 1
        before = unread(alice)
        expect(alice, 'REPLY 1 日本語', 'EDIT end with . or /CANCEL')
        alice.send('本文\n//SAVE\n'.encode())
        expect(alice, '/SAVE', 'DRAFT STORED 1')
        expect(other_session, 'RESUME', 'DRAFT RESUMED')
        h, t, body = preview(other_session)
        assert b'PARENT 1' in h and body == '本文\r\n/SAVE\r\n'.encode()
        expect(other_session, '/UNDO', 'ERR no undo')
        alice.send(b'newer\n')
        expect(alice, '/SAVE', 'DRAFT STORED 2')
        other_session.send(b'stale\n')
        expect(other_session, '/SAVE', 'ERR draft conflict')
        assert b'stale' in preview(other_session)[2]
        expect(other_session, '/CANCEL', 'CANCELLED')
        expect(other_session, 'DRAFT DELETE 1', 'ERR draft conflict')
        expect(other_session, 'DRAFT', 'DRAFT STORED 2')
        expect(other_session, 'RESUME', 'DRAFT RESUMED')
        assert preview(other_session)[2].endswith(b'newer\r\n')
        expect(other_session, '/CANCEL', 'CANCELLED')
        auth(guest, 'bob')
        expect(guest, 'DRAFT', 'DRAFT NONE')
        expect(guest, 'DRAFT DELETE 2', 'ERR draft conflict')
        expect(alice, '/CANCEL', 'CANCELLED')
        assert unread(alice) == before
    finally:
        server.close(crash=True)
        alice.close()
        other_session.close()
        guest.close()


def check_hidden_parent_after_restart(binary, board, args):
    server = Server(binary, board, **args)
    alice, other_session = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(other_session, 'alice')
        expect(alice, 'DRAFT', 'DRAFT STORED 2')
        expect(alice, 'RESUME', 'DRAFT RESUMED')
        assert preview(alice)[2].endswith(b'newer\r\n')
        expect(other_session, 'BOARD 2', 'BOARD 2 Private')
        expect(other_session, 'HIDE 1', 'HIDDEN SAVED 1')
        expect(alice, '/SAVE', 'ERR article hidden')
        expect(alice, '.', 'ERR article hidden')
        expect(alice, 'RESUME', 'ERR article hidden')
        expect(other_session, 'RESTORE 1', 'RESTORED 1')
        expect(alice, 'RESUME', 'DRAFT RESUMED')
        expect(alice, '.', 'SAVED 2')
        expect(alice, 'DRAFT', 'DRAFT STORED 2')
        assert read(other_session, 2)[1:] == ('日本語', '本文\r\n/SAVE\r\nnewer\r\n')
    finally:
        alice.close()
        other_session.close()
        server.close()


def check_removal_after_acl_loss(binary, board, args, config):
    config.write_text('1|0|all|member|Main\n2|1|u2|u2|Private\n')
    server = Server(binary, board, **args)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        expect(alice, 'RESUME', 'ERR board unavailable')
        expect(alice, 'DRAFT', 'DRAFT STORED 2')
        expect(alice, 'DRAFT DELETE 0', 'ERR draft revision')
        expect(alice, 'DRAFT DELETE 2', 'DRAFT REMOVED')
        expect(alice, 'RESUME', 'DRAFT NONE')
    finally:
        alice.close()
        server.close()
    config.write_text('1|0|all|member|Main\n2|1|u1|u1|Private\n')


def check_telnet_drafts(binary, board, args):
    server = Server(binary, board, **args, menu=True, telnet=True, language='en')
    alice = TelnetClient(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        alice.cmd('POST empty', b'Body > ')
        assert b'revision 4' in alice.cmd('/SAVE', b'Body > ')
        alice.cmd('/CANCEL')
        assert b'Draft resumed' in alice.cmd('RESUME', b'Body > ')
        alice.cmd('x' * 1022, b'Body > ')
        assert b'revision 5' in alice.cmd('/SAVE', b'Body > ')
        alice.cmd('/CANCEL')
        alice.cmd('LANG ja')
        assert '再開しました'.encode() in alice.cmd('RESUME', '本文 > '.encode())
        assert '保存下書き'.encode() in alice.cmd('/SAVE', '本文 > '.encode())
        alice.cmd('/CANCEL')
    finally:
        alice.close()
        server.close()


def probe_restart(binary, board, users):
    return subprocess.run(
        [binary, '0', str(board), str(users)], capture_output=True, timeout=10
    )


def check_damaged_records(binary, board, users, raw):
    drows = [(offset, row) for offset, row in records(raw) if row[0] == ord('D')]
    assert len(drows[-1][1]) == 1152
    # Validate record framing, reserved bytes, lengths and checksums without repairing corrupt input.
    offset, row = drows[-1]
    for field, value in [(4, 999), (16, 999), (20, 81), (24, 1025), (28, 1)]:
        bad = bytearray(raw)
        part = bytearray(row)
        struct.pack_into('<I', part, field, value)
        h = 2166136261
        for byte in part[:1148]:
            h = ((h ^ byte) * 16777619) & 0xFFFFFFFF
        struct.pack_into('<I', part, 1148, h)
        bad[offset : offset + 1152] = part
        users.write_bytes(bad)
        result = probe_restart(binary, board, users)
        assert result.returncode and users.read_bytes() == bad
    for cut in [1, 1025]:
        users.write_bytes(raw[:-cut])
        result = probe_restart(binary, board, users)
        assert result.returncode and users.read_bytes() == raw[:-cut]
    users.write_bytes(raw)


def check_partial_write(binary, board, users, args, raw, snapshot):
    import fault_io as resource

    limit = len(raw) + 576

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(binary, board, **args, preexec_fn=size_limit, options=["--user-log", "-"])
    alice, guest = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        expect(alice, 'RESUME', 'DRAFT RESUMED')
        expect(alice, '/SAVE', 'ERR member storage unavailable')
        expect(alice, '/CANCEL', 'CANCELLED')
        expect(alice, 'DRAFT', 'ERR member storage unavailable')
        guest.send(b'LOGIN alice\n' + PASSWORD.encode() + b'\n')
        guest.expect(b'PASSWORD')
        guest.expect(b'ERR member storage unavailable')
        expect(alice, 'PING', 'PONG')
    finally:
        alice.close()
        guest.close()
        server.close()
    assert users.stat().st_size == limit and board.read_bytes() == snapshot
    result = probe_restart(binary, board, users)
    assert result.returncode and users.stat().st_size == limit
    print(
        'PASS: actual partial draft write never acknowledges success; subsequent member operations/auth stop and restart rejects partial record'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='saved-draft-') as directory:
        root = pathlib.Path(directory)
        board = root / 'board'
        users = root / 'users'
        config = root / 'boards'
        admins = root / 'admins'
        register_members(binary, board, users)
        config.write_text('1|0|all|member|Main\n2|1|u1|u1|Private\n')
        admins.write_text('1\n')
        args = dict(members=users, catalog=config, admins=admins)
        check_revision_conflict(binary, board, args)
        raw = users.read_bytes()
        snapshot = board.read_bytes()
        assert len([r for _, r in records(raw) if r[0] == ord('D')]) == 2
        print(
            'PASS: member/board isolation, save/resume, UTF-8 and escape, stale-session conflict, exact revision delete and unchanged unread state'
        )
        check_hidden_parent_after_restart(binary, board, args)
        check_removal_after_acl_loss(binary, board, args, config)
        print(
            'PASS: forced restart retains saved draft; resume/save/post recheck hidden parent and ACL; explicit removal works after ACL loss'
        )
        check_telnet_drafts(binary, board, args)
        raw = users.read_bytes()
        snapshot = board.read_bytes()
        check_damaged_records(binary, board, users, raw)
        print(
            'PASS: empty/max-size drafts, revision sequence after deletion, English/Japanese Telnet, corrupt/truncated journal rejected unchanged'
        )
        if os.name == 'posix':
            check_partial_write(binary, board, users, args, raw, snapshot)


if __name__ == '__main__':
    run(sys.argv[1])
