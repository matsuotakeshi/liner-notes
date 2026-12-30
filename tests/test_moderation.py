"""Authority, all read paths, durable moderation, and real short-write failure."""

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
from test_notes import page, navigate
from test_ui import Menu
from test_telnet import Client as TelnetClient


def expect(c, command, result):
    c.send((command + '\n').encode())
    c.expect(result.encode())


def inspect(c, id):
    c.send(f'INSPECT {id}\n'.encode())
    header = c.line()
    title = c.line()
    size = int(c.line().split()[1])
    while len(c.buf) < size:
        c.buf += c.sock.recv(8192)
    body, c.buf = c.buf[:size], c.buf[size:]
    c.expect(b'END')
    return header, title, body


def checksum(row):
    h = 2166136261
    for b in row[:28]:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return struct.pack('<I', h)


def malformed_actions(original):
    """Keep the sequence, timestamp and checksum valid to exercise action validation."""
    for offset, value in [(0, ord('X')), (1, 2), (2, 1), (3, 1)]:
        row = bytearray(original)
        row[offset] = value
        row[28:] = checksum(row)
        yield bytes(row)

    # A kick must be enabled. A suspension cannot carry a board or target its actor.
    for kind, enabled, target, board in [(b'K', 0, 2, 0), (b'S', 1, 2, 1), (b'S', 0, 1, 0)]:
        row = bytearray(original)
        struct.pack_into('<cB', row, 0, kind, enabled)
        struct.pack_into('<III', row, 8, target, board, 1)
        row[28:] = checksum(row)
        yield bytes(row)


def seed_threads_without_admin(binary, data, users):
    bbs = Server(binary, data, members=users)
    alice, bob = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        expect(alice, 'ADMIN', 'ROLE member')  # First registered user has no special rights.
        for command in ['HIDE 1', 'RESTORE 1', 'INSPECT 1']:
            expect(alice, command, 'ERR admin required')
        assert post(bob, 'secret-root', 'secret-root-body') == 1
        assert post(bob, 'secret-child', 'secret-child-body', 1) == 2
        assert post(bob, 'sibling', 'sibling body', 1) == 3
        assert post(bob, 'grandchild', 'grandchild body', 2) == 4
        assert post(bob, 'other', 'other body') == 5
    finally:
        alice.close()
        bob.close()
        bbs.close()


def check_board_authority(alice, bob, guest):
    expect(alice, 'ADMIN', 'ROLE admin')
    expect(bob, 'ADMIN', 'ROLE member')
    expect(guest, 'ADMIN', 'ROLE guest')
    expect(bob, 'BOARD 2', 'BOARD 2 Private')
    private = post(bob, 'private-secret', 'private body')
    expect(alice, 'BOARD 2', 'ERR board unavailable')
    expect(alice, f'HIDE {private}', 'ERR no article')
    expect(bob, 'BOARD 3', 'BOARD 3 Notices')
    notice = post(bob, 'notice', 'notice body')
    expect(alice, 'BOARD 3', 'BOARD 3 Notices')
    expect(alice, 'POST nope', 'ERR posting denied')
    expect(alice, f'HIDE {notice}', f'HIDDEN SAVED {notice}')
    expect(alice, f'RESTORE {notice}', f'RESTORED {notice}')
    expect(alice, 'BOARD 1', 'BOARD 1 Public')
    expect(bob, 'BOARD 1', 'BOARD 1 Public')


def check_hide_during_reply(alice, bob, guest, journal):
    # A draft accepted before moderation must be checked again at commit.
    expect(bob, 'REPLY 2 started before hide', 'EDIT end with . or /CANCEL')
    expect(alice, 'HIDE 2', 'HIDDEN SAVED 2')
    bob.send(b'draft\n.\n')
    bob.expect(b'ERR article hidden')
    for client in [alice, guest]:
        expect(client, 'READ 2', 'HIDDEN 2 PARENT 1')
    for client in [bob, guest]:
        for command in ['HIDE 2', 'RESTORE 2', 'INSPECT 2']:
            expect(client, command, 'ERR admin required')
        for command in ['REPLY 2 forbidden']:
            expect(client, command, 'ERR article hidden' if client == bob else 'ERR login required')
    header, title, body = inspect(alice, 2)
    assert (
        b'HIDDEN 1' in header
        and title == b'TITLE secret-child'
        and body == b'secret-child-body\r\n'
    )
    expect(alice, 'HIDE 1', 'HIDDEN SAVED 1')
    length = journal.stat().st_size
    expect(alice, 'HIDE 1', 'HIDDEN SAVED 1')
    assert journal.stat().st_size == length


def check_hidden_read_paths(alice, bob, guest):
    for client in [alice, bob, guest]:
        for command in ['LIST', 'NOTES', 'TREE 1', 'TREE 2']:
            h, rows, _ = page(client, command)
            output = b'\n'.join([h] + rows)
            assert b'secret-root' not in output and b'secret-child' not in output
            assert not any(row.startswith((b'HIDDEN ', b'WITHDRAWN ')) for row in rows)
            assert b'sibling' not in output and b'grandchild' not in output
        expect(client, 'READ 1', 'HIDDEN 1 PARENT 0')
        expect(client, 'CHILD', 'ERR no neighbour')
        expect(client, 'READ 4', 'HIDDEN 4 PARENT 2')
        expect(client, 'PARENT', 'ERR no neighbour')
    assert unread(bob) == [5]
    assert unread(bob, 1) == []
    navigate(bob, 'NEW', 5)
    expect(bob, 'SEEN 1', 'ERR article hidden')
    expect(bob, 'UNSEEN 2', 'ERR article hidden')
    expect(alice, 'INSPECT 999', 'ERR no article')


def check_live_moderation(binary, data, users, catalog, admins, journal):
    bbs = Server(binary, data, members=users, catalog=catalog, admins=admins)
    alice, bob, guest = Client(bbs.port), Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        check_board_authority(alice, bob, guest)
        alice.close()
        bob.close()
        guest.close()
        bbs.close()
        before = data.read_bytes()
        bbs = Server(binary, data, members=users, catalog=catalog, admins=admins)
        alice, bob, guest = Client(bbs.port), Client(bbs.port), Client(bbs.port)
        auth(alice, 'alice')
        auth(bob, 'bob')
        check_hide_during_reply(alice, bob, guest, journal)
        check_hidden_read_paths(alice, bob, guest)
        print(
            'PASS: explicit admin bootstrap, worker-side authority, board ACLs and read-only-board moderation'
        )
        print(
            'PASS: hidden content excluded from READ/LIST/NOTES/TREE/navigation/unread; children and IDs preserved'
        )
        print(
            'PASS: draft commit rechecks hidden parent; admin-only inspection and idempotent hide'
        )
    finally:
        bbs.close(crash=True)
        alice.close()
        bob.close()
        guest.close()
    assert data.read_bytes() == before
    return before


def check_restore_after_crash(binary, data, users, catalog, admins, before):
    bbs = Server(binary, data, members=users, catalog=catalog, admins=admins)
    alice, bob = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        expect(bob, 'READ 1', 'HIDDEN 1 PARENT 0')
        assert unread(bob) == [5]
        expect(alice, 'RESTORE 1', 'RESTORED 1')
        assert unread(bob) == [1, 3, 5]
        expect(bob, 'READ 4', 'HIDDEN 4 PARENT 2')
        expect(alice, 'RESTORE 2', 'RESTORED 2')
        assert read(bob, 1)[1:] == ('secret-root', 'secret-root-body\r\n')
        assert read(bob, 2)[0] == 1 and read(bob, 4)[0] == 2
        assert unread(bob) == [1, 2, 3, 4, 5]  # Hide did not silently mark anything read.
        expect(alice, 'HIDE 2', 'HIDDEN SAVED 2')
    finally:
        alice.close()
        bob.close()
        bbs.close()
    assert data.read_bytes() == before


def check_moderation_journal(journal):
    raw = journal.read_bytes()
    assert raw[:8] == b'RTMOD001' and (len(raw) - 8) % 32 == 0
    for seq, offset in enumerate(range(8, len(raw), 32), 1):
        row = raw[offset : offset + 32]
        assert row[0] == ord('M') and struct.unpack_from('<I', row, 4)[0] == seq
        assert (
            struct.unpack_from('<I', row, 16)[0] == 1
            and struct.unpack_from('<Q', row, 20)[0] > 0
        )
        assert row[28:] == checksum(row)
    return raw


def check_revoked_admin(binary, data, users, catalog):
    # Removing admin configuration does not remove moderation or grant a bypass.
    bbs = Server(binary, data, members=users, catalog=catalog)
    alice = Client(bbs.port)
    try:
        auth(alice, 'alice')
        expect(alice, 'ADMIN', 'ROLE member')
        expect(alice, 'RESTORE 2', 'ERR admin required')
        expect(alice, 'READ 2', 'HIDDEN 2 PARENT 1')
    finally:
        alice.close()
        bbs.close()


def damaged_journals(raw):
    badrows = [raw[:7], b'RTEXTRA1' + raw[8:], raw[:-1], raw[:-1] + bytes([raw[-1] ^ 1])]
    badrows.extend(raw[:-32] + row for row in malformed_actions(raw[-32:]))
    for pos, value in [(8, 9999), (12, 99), (16, 999), (4, 999), (24, 60)]:
        broken = bytearray(raw)
        row = bytearray(broken[-32:])
        struct.pack_into('<I', row, pos, value)
        row[28:] = checksum(row)
        broken[-32:] = row
        badrows.append(bytes(broken))
    return badrows


def check_invalid_startup(binary, data, users, catalog, admins, journal, raw, before):
    for invalid in ['999\n', '0\n', '1\n1\n', 'alice\n', '1000000000000000000000000000000\n']:
        admins.write_text(invalid)
        result = subprocess.run(
            [binary, '--admins', str(admins), '0', str(data), str(users), str(catalog)],
            capture_output=True,
            timeout=10,
        )
        assert result.returncode and b'admins:' in result.stderr
        assert journal.read_bytes() == raw and data.read_bytes() == before
    admins.write_text('1\n')
    badrows = damaged_journals(raw)
    for broken in badrows:
        journal.write_bytes(broken)
        result = subprocess.run(
            [binary, '--admins', str(admins), '0', str(data), str(users), str(catalog)],
            capture_output=True,
            timeout=10,
        )
        assert result.returncode and b'moderation:' in result.stderr
        assert journal.read_bytes() == broken and data.read_bytes() == before
    journal.write_bytes(raw)


def check_menu_moderation(binary, data, users, catalog, admins):
    # Same commands and presentation through menu and Telnet adapters.
    bbs = Server(binary, data, members=users, catalog=catalog, admins=admins, menu=True)
    alice = Menu(bbs.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', '> ')
        alice.cmd(PASSWORD)
        assert '管理者' in alice.cmd('ADMIN')
        assert '非表示' in alice.cmd('READ 2')
        assert '管理者確認' in alice.cmd('INSPECT 2')
        alice.cmd('LANG en')
        assert 'Administrator' in alice.cmd('ADMIN')
        assert 'Local hide cleared' in alice.cmd('RESTORE 2')
        assert 'now hidden' in alice.cmd('HIDE 2')
    finally:
        alice.close()
        bbs.close()


def check_telnet_moderation(binary, data, users, catalog, admins):
    bbs = Server(
        binary,
        data,
        members=users,
        catalog=catalog,
        admins=admins,
        menu=True,
        telnet=True,
        language='en',
    )
    alice = TelnetClient(bbs.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        assert b'Administrator' in alice.cmd('ADMIN')
        assert b'Local hide cleared' in alice.cmd('RESTORE 2')
        assert b'now hidden' in alice.cmd('HIDE 2')
    finally:
        alice.close()
        bbs.close()


def check_restore_short_write(binary, data, users, catalog, admins, journal, before):
    import fault_io as resource

    limit = journal.stat().st_size + 16

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    bbs = Server(
        binary,
        data,
        members=users,
        catalog=catalog,
        admins=admins,
        preexec_fn=size_limit,
        options=["--user-log", "-"],
    )
    alice, bob = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        expect(alice, 'RESTORE 2', 'ERR moderation storage uncertain')
        expect(alice, 'READ 2', 'ERR moderation storage unavailable')
        expect(bob, 'LIST', 'ERR moderation storage unavailable')
        expect(bob, 'PING', 'PONG')
    finally:
        alice.close()
        bob.close()
        bbs.close()
    assert journal.stat().st_size == limit and data.read_bytes() == before
    result = subprocess.run(
        [binary, '0', str(data), str(users), str(catalog)], capture_output=True, timeout=10
    )
    assert result.returncode and b'moderation:' in result.stderr
    print(
        'PASS: OS short-write never acknowledges restore; board access stops, corrupt restart refused, other I/O survives'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='moderation-') as d:
        root = pathlib.Path(d)
        data = root / 'board'
        users = root / 'users'
        journal = root / 'board.moderation'
        admins = root / 'admins'
        catalog = root / 'catalog'
        seed_threads_without_admin(binary, data, users)
        admins.write_text('# Explicit operator-assigned member IDs\n1\n', encoding='utf-8')
        catalog.write_text(
            '1|0|all|member|Public\n2|0|u2|u2|Private\n3|0|all|u2|Notices\n', encoding='utf-8'
        )
        before = check_live_moderation(binary, data, users, catalog, admins, journal)
        check_restore_after_crash(binary, data, users, catalog, admins, before)
        raw = check_moderation_journal(journal)
        print(
            'PASS: forced restart retains hides; restore preserves exact source and unread state; durable actor/time audit'
        )
        check_revoked_admin(binary, data, users, catalog)
        check_invalid_startup(binary, data, users, catalog, admins, journal, raw, before)
        print(
            'PASS: revoked roles, invalid admin config, damaged/truncated/mismatched journals fail without rewriting originals'
        )
        check_menu_moderation(binary, data, users, catalog, admins)
        check_telnet_moderation(binary, data, users, catalog, admins)
        print(
            'PASS: Japanese/English menus and real Telnet share moderation authority and behavior'
        )
        if os.name == 'posix':
            check_restore_short_write(binary, data, users, catalog, admins, journal, before)


if __name__ == '__main__':
    run(sys.argv[1])
