"""History is authorized, bounded, read-only, and safe before further appends."""

import os
import pathlib
import struct
import sys
import tempfile
import time
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect, checksum, malformed_actions
from test_notes import page
from test_ui import Menu
from test_telnet import Client as TelnetClient


def history(c, command='AUDIT'):
    header, rows, next_id = page(c, command)
    assert header.startswith(b'AUDIT ')
    entries = []
    for row in rows:
        parts = row.split()
        assert parts[0] == b'EVENT' and len(parts) == 8, row
        entries.append(
            (
                int(parts[1]),
                parts[2].decode(),
                int(parts[3]),
                parts[4].decode(),
                parts[5].decode(),
                int(parts[6]),
                int(parts[7]),
            )
        )
    return entries, next_id


def prepare_article_audit(binary, data, users, admins, config, title, body):
    server = Server(binary, data, members=users)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name, True)
        assert post(bob, title, body) == 1
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()
    admins.write_text('1\n3\n')
    config.write_text('1|0|all|member|Public\n2|0|u3|u3|Private\n')
    return dict(members=users, admins=admins, catalog=config)


def create_audit_accounts(binary, data, users):
    server = Server(binary, data, members=users)
    alice, carol, bob = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(carol, 'carol', True)
        auth(bob, 'bob', True)
        assert post(bob, 'Hidden secret title', 'Hidden secret body') == 1
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def login_audit_participants(alice, carol, bob):
    auth(alice, 'alice')
    auth(carol, 'carol')
    auth(bob, 'bob')


def record_moderation_events(binary, data, args):
    server = Server(binary, data, **args)
    alice, carol, bob = Client(server.port), Client(server.port), Client(server.port)
    try:
        login_audit_participants(alice, carol, bob)
        assert history(alice) == ([], 0)
        expect(carol, 'BOARD 2', 'BOARD 2 Private')
        assert post(carol, 'private title', 'private body') == 2
        for _ in range(6):
            expect(alice, 'HIDE 1', 'HIDDEN SAVED 1')
            expect(alice, 'RESTORE 1', 'RESTORED 1')
        expect(alice, 'SUSPEND 3', 'SUSPENDED 3')
        expect(alice, 'RESUME 3', 'RESUMED 3')
        expect(carol, 'HIDE 2', 'HIDDEN SAVED 2')
        expect(carol, 'RESTORE 2', 'RESTORED 2')
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def check_history_visibility(alice, carol, bob, guest):
    expect(bob, 'AUDIT', 'ERR admin required')
    expect(guest, 'AUDIT 1', 'ERR admin required')
    first, cursor = history(alice)
    assert [e[0] for e in first] == list(range(14, 6, -1)) and cursor == 6
    tail, last = history(alice, f'AUDIT {cursor}')
    assert [e[0] for e in tail] == list(range(6, 0, -1)) and last == 0
    assert {e[4] for e in first + tail} == {'HIDE', 'RESTORE', 'SUSPEND', 'RESUME'}
    assert all(e[2:4] == (1, 'alice') and e[1].endswith('Z') for e in first + tail)
    full, _ = history(carol)
    assert [e[0] for e in full] == list(range(16, 8, -1))
    assert full[0][2:] == (2, 'carol', 'RESTORE', 2, 2)
    assert history(alice, 'AUDIT 1')[0][0][4] == 'HIDE'
    return first


def check_invalid_cursors(alice, first):
    for cmd in [
        'AUDIT 0',
        'AUDIT -1',
        'AUDIT +1',
        'AUDIT 17',
        'AUDIT 4294967295',
        'AUDIT 4294967296',
        'AUDIT 999999999999999999999',
        'AUDIT 1 extra',
    ]:
        expect(alice, cmd, 'ERR audit cursor')
    assert history(alice)[0] == first


def check_read_only_history(binary, data, users, args, journal):
    original = journal.read_bytes()
    source = data.read_bytes()
    account = users.read_bytes()
    assert len(original) == 8 + 16 * 32
    server = Server(binary, data, **args)
    alice, carol, bob, guest = (
        Client(server.port),
        Client(server.port),
        Client(server.port),
        Client(server.port),
    )
    try:
        login_audit_participants(alice, carol, bob)
        first = check_history_visibility(alice, carol, bob, guest)
        check_invalid_cursors(alice, first)
        print(
            'PASS: admin-only history, per-board read ACLs, four actions, actor ID/name, UTC and newest-first pagination'
        )
    finally:
        alice.close()
        bob.close()
        carol.close()
        guest.close()
        server.close()
    assert (
        journal.read_bytes() == original
        and data.read_bytes() == source
        and users.read_bytes() == account
    )
    print(
        'PASS: history inspection, denied requests and invalid cursors never rewrite data or add audit records'
    )
    return original


def check_appends_after_read(binary, data, args, journal, original):
    server = Server(binary, data, **args)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        _, cursor = history(alice)
        history(alice, 'AUDIT 3')  # Leave the journal's read offset away from EOF.
        expect(alice, 'HIDE 1', 'HIDDEN SAVED 1')
        assert [e[0] for e in history(alice, f'AUDIT {cursor}')[0]] == list(range(6, 0, -1))
        assert history(alice)[0][0][0] == 17
        expect(alice, 'SUSPEND 3', 'SUSPENDED 3')
        history(alice, 'AUDIT 2')
        expect(alice, 'RESUME 3', 'RESUMED 3')
        expect(alice, 'RESTORE 1', 'RESTORED 1')
    finally:
        alice.close()
        server.close()
    complete = journal.read_bytes()
    assert complete.startswith(original) and len(complete) == 8 + 20 * 32
    return complete


def check_localized_history(binary, data, args):
    server = Server(binary, data, **args, menu=True)
    alice = Menu(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', '> ')
        alice.cmd(PASSWORD)
        view = alice.cmd('AUDIT')
        assert '管理操作履歴' in view and '操作者 1:alice' in view and '会員の停止解除' in view
        assert 'Hidden secret' not in view and 'private' not in view
        assert '#1 ' in alice.cmd('1')  # Numeric selection means history sequence, not READ.
        alice.cmd('LANG en')
        assert 'Moderation history' in alice.cmd('AUDIT')
        assert 'Actor' in alice.cmd('+')
    finally:
        alice.close()
        server.close()


def check_telnet_history(binary, data, args):
    server = Server(binary, data, **args, menu=True, telnet=True, language='en')
    alice = TelnetClient(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        assert b'Moderation history' in alice.cmd('AUDIT') and b'Actor' in alice.cmd('+')
    finally:
        alice.close()
        server.close()


def write_private_history(journal):
    # Large history: bounded scans even when all recent records are private.
    fixture = bytearray(b'RTMOD001')
    for seq in range(1, 10021):
        row = bytearray(32)
        row[0] = ord('M')
        row[1] = seq % 2
        struct.pack_into(
            '<IIIIQ',
            row,
            4,
            seq,
            1 if seq == 1 else 2,
            1 if seq == 1 else 2,
            2,
            1700000000 + seq,
        )
        row[28:] = checksum(row)
        fixture += row
    journal.write_bytes(fixture)
    return fixture


def check_bounded_pagination(binary, data, args, journal, fixture):
    server = Server(binary, data, **args, menu=True)
    alice, carol = Menu(server.port), Menu(server.port)
    try:
        for client, name in [(alice, 'alice'), (carol, 'carol')]:
            client.until()
            client.cmd('LOGIN ' + name, '> ')
            client.cmd(PASSWORD)
            client.cmd('RAW', 'RAW\r\n')
        rows, cursor = history(alice)
        assert rows == [] and cursor == 10020 - 256
        start = time.monotonic()
        expect(carol, 'PING', 'PONG')
        assert time.monotonic() - start < 1
        found = []
        pages = 1
        while cursor:
            rows, next_id = history(alice, f'AUDIT {cursor}')
            found += rows
            pages += 1
            assert next_id < cursor
            cursor = next_id
        assert [r[0] for r in found] == [1] and pages == 40
        assert history(carol, 'AUDIT 10001')[0][0][0] == 10001
        carol.cmd('MENU')
        carol.cmd('AUDIT')
        assert '#10001 ' in carol.cmd('10001')
    finally:
        alice.close()
        carol.close()
        server.close()
    assert journal.read_bytes() == fixture
    print(
        'PASS: history above 10000 entries, uint32 cursors, bounded 256-record scans and isolated connections'
    )


def check_damaged_history(binary, data, args, journal, fixture):
    # Change the last action only after successful replay. Include a full
    # record with a valid checksum, as well as the truncated history.
    invalid = next(malformed_actions(fixture[-32:]))
    for damaged in (fixture[:-32] + invalid, b'RTMOD001'):
        journal.write_bytes(fixture)
        server = Server(binary, data, **args)
        alice = Client(server.port)
        try:
            auth(alice, 'alice')
            with journal.open('r+b') as f:
                f.seek(8)
                f.write(damaged[8:])
                f.truncate()
            expect(alice, 'AUDIT', 'ERR moderation storage unavailable')
            expect(alice, 'HIDE 1', 'ERR moderation storage unavailable')
            expect(alice, 'READ 1', 'ERR moderation storage unavailable')
            expect(alice, 'PING', 'PONG')
        finally:
            alice.close()
            server.close()
        assert journal.read_bytes() == damaged


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='audit-') as directory:
        root = pathlib.Path(directory)
        data = root / 'board'
        users = root / 'users'
        journal = root / 'board.moderation'
        admins = root / 'admins'
        config = root / 'boards'
        create_audit_accounts(binary, data, users)
        admins.write_text('1\n2\n')
        config.write_text('1|0|all|member|Public\n2|0|u2|u2|Private\n')
        args = dict(members=users, catalog=config, admins=admins)
        record_moderation_events(binary, data, args)
        original = check_read_only_history(binary, data, users, args, journal)
        complete = check_appends_after_read(binary, data, args, journal, original)
        check_localized_history(binary, data, args)
        check_telnet_history(binary, data, args)
        assert journal.read_bytes() == complete
        print(
            'PASS: reads preserve later article/account appends; paging remains stable across new events and restart'
        )
        print('PASS: localized Japanese/English history, numeric history navigation and Telnet')
        fixture = write_private_history(journal)
        check_bounded_pagination(binary, data, args, journal, fixture)
        if os.name == 'posix':
            check_damaged_history(binary, data, args, journal, fixture)
            print(
                'PASS: runtime history read failure fails closed without further writes; other I/O survives'
            )


if __name__ == '__main__':
    run(sys.argv[1])
