"""Unified history remains durable, authorized and stable across both journals."""

from preference_assertions import assert_preferences_only
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
from journal_fixture import journal_checksum
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_audit import history
from test_ui import Menu


def checksum(row):
    h = journal_checksum(row[:508])
    struct.pack_into('<I', row, 508, h)


def malformed_journals(original):
    """Preserve the checksum so the reader has to verify the record layout."""
    for label, index, offset, replacement in [
        ('future anchor', 0, 348, struct.pack('<I', 999999)),
        ('decreasing anchor', 2, 348, struct.pack('<I', 1)),
        ('unknown metadata flag', 0, 1, b'\x02'),
        ('reserved header', 0, 3, b'\x01'),
        ('embedded NUL', 0, 20, b'\0'),
        ('before timestamp', 0, 339, b'\x01'),
        ('after anchor', 0, 352, b'\x01'),
        ('legacy timestamp', 0, 1, b'\0'),
    ]:
        data = bytearray(original)
        start = 8 + 512 * index
        row = data[start : start + 512]
        row[offset : offset + len(replacement)] = replacement
        checksum(row)
        data[start : start + 512] = row
        yield label, data


def seed_public_article(binary, data, users):
    server = Server(binary, data, members=users)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name, True)
        assert post(bob, 'original secret', 'secret body') == 1
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def record_article_events(alice, bob, carol):
    for i in range(4):
        expect(bob, f'RETITLE 1 title-{i}', 'RETITLED 1')
        expect(alice, 'HIDE 1', 'HIDDEN SAVED 1')
        expect(alice, 'RESTORE 1', 'RESTORED 1')
    expect(bob, 'WITHDRAW 1', 'WITHDRAW CONFIRM 1')
    expect(carol, 'WITHDRAW 1', 'WITHDRAW CONFIRM 1')
    expect(bob, 'HANDLE Bob', 'PROFILE SAVED')
    expect(bob, 'WITHDRAW 1 CONFIRM', 'WITHDRAW SAVED 1')
    expect(bob, 'WITHDRAW 1 CONFIRM', 'WITHDRAW SAVED 1')
    expect(carol, 'BOARD 2', 'BOARD 2 Private')
    assert post(carol, 'private secret', 'private body') == 2
    expect(carol, 'RETITLE 2 private revised', 'RETITLED 2')
    expect(carol, 'WITHDRAW 2 CONFIRM', 'WITHDRAW SAVED 2')


def check_visibility_and_cursor(alice, bob, carol):
    expect(bob, 'AUDIT', 'ERR admin required')
    rows, cursor = history(alice)
    assert [event[0] for event in rows] == list(range(13, 5, -1)) and cursor == 5
    assert rows[0][2:] == (2, 'bob', 'WITHDRAW', 1, 1)
    assert all(event[1].endswith('Z') for event in rows)
    assert [event[4] for event in rows[:4]] == ['WITHDRAW', 'RESTORE', 'HIDE', 'RETITLE']
    assert [event[0] for event in history(carol)[0]][:2] == [15, 14]
    tail = history(alice, f'AUDIT {cursor}')
    expect(alice, 'SUSPEND 2', 'SUSPENDED 2')
    expect(alice, 'RESUME 2', 'RESUMED 2')
    assert history(alice, f'AUDIT {cursor}') == tail


def check_mixed_history(binary, data, server_options):
    server = Server(binary, data, **server_options)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name)
        record_article_events(alice, bob, carol)
        check_visibility_and_cursor(alice, bob, carol)
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def snapshot_journals(directory, data, users, extra):
    assert extra.stat().st_size == 8 + 7 * 512  # HANDLE now lives in the separate profile journal
    snapshot = {
        f: f.read_bytes()
        for f in (data, users, extra, directory / 'board.moderation', directory / 'users.profile')
    }
    # Only the article events consume combined history positions. The four
    # title edits each precede a hide/restore pair, then three edits follow.
    anchors = []
    for index in range(7):
        start = 8 + index * 512
        row = snapshot[extra][start : start + 512]
        assert row[1:4] == b'\x01\0\0'
        assert struct.unpack_from('<I', row, 4)[0] == index + 1
        assert struct.unpack_from('<Q', row, 340)[0] > 0
        anchors.append(struct.unpack_from('<I', row, 348)[0])
    assert anchors == [0, 2, 4, 6, 8, 8, 8]
    return snapshot


def check_localized_history(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True)
    alice = Menu(server.port)
    try:
        assert 'AUDIT 操作履歴' not in alice.until()
        assert '管理者権限が必要' in alice.cmd('AUDIT REFRESH')
        alice.cmd('LOGIN alice', '> ')
        alice.cmd(PASSWORD)
        assert 'AUDIT 操作履歴' in alice.cmd('MENU')
        view = alice.cmd('AUDIT REFRESH')
        assert 'AUDIT REFRESH: 最新の履歴' in view
        assert '記事を取り消し' in view and '記事の題名を変更' in view and '2:bob' in view
        assert 'secret' not in view and 'title-' not in view and 'private' not in view
        assert 'Liner notes' in alice.cmd('MENU')
        alice.cmd('LANG en')
        assert 'AUDIT Operation history' in alice.cmd('?')
        view = alice.cmd('AUDIT REFRESH')
        assert 'AUDIT REFRESH: Latest' in view
        assert 'Withdraw article' in view and 'Change article title' in view
        assert '#1 ' in alice.cmd('+')
    finally:
        alice.close()
        server.close()


def write_legacy_records(snapshot, extra):
    # Older records have no timestamp or cross-journal ordering information.
    legacy = bytearray(snapshot[extra])
    for start in range(8, len(legacy), 512):
        row = bytearray(legacy[start : start + 512])
        row[1] = 0
        row[340:352] = bytes(12)
        checksum(row)
        legacy[start : start + 512] = row
    extra.write_bytes(legacy)


def check_legacy_append(binary, data, server_options):
    server = Server(binary, data, **server_options)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        rows, _ = history(alice, 'AUDIT 7')
        assert [event[0] for event in rows] == [5, 4, 3, 2, 1]
        assert all(event[1] == 'unknown' for event in rows)
        expect(alice, 'RESTORE 1', 'ERR article withdrawn')
        assert post(alice, 'new', 'new') == 3
        expect(alice, 'RETITLE 3 newer', 'RETITLED 3')
        assert history(alice)[0][0][0] == 18
    finally:
        alice.close()
        server.close()


def check_restart_and_read_failure(binary, data, server_options, extra):
    server = Server(binary, data, **server_options)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        assert history(alice)[0][0][0] == 18
        if os.name == 'posix':
            with extra.open('r+b') as f:
                f.truncate(8)
            expect(alice, 'AUDIT', 'ERR extras storage')
            expect(alice, 'READ 3', 'ERR extras storage')
            expect(alice, 'PING', 'PONG')
    finally:
        alice.close()
        server.close()


def check_malformed_metadata(binary, data, users, config, snapshot, extra):
    for label, bad in malformed_journals(snapshot[extra]):
        extra.write_bytes(bad)
        result = subprocess.run(
            [binary, '0', str(data), str(users), str(config)], capture_output=True, timeout=10
        )
        assert result.returncode and b'extras:' in result.stderr, label
        assert extra.read_bytes() == bad, label


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='content-audit-') as d:
        directory = pathlib.Path(d)
        data, users, admins, config = [
            directory / n for n in ('board', 'users', 'admins', 'config')
        ]
        extra = directory / 'board.extras'
        seed_public_article(binary, data, users)
        admins.write_text('1\n3\n')
        config.write_text('1|0|all|member|Public\n2|0|u3|u3|Private\n')
        server_options = dict(members=users, admins=admins, catalog=config)
        check_mixed_history(binary, data, server_options)
        snapshot = snapshot_journals(directory, data, users, extra)
        check_localized_history(binary, data, server_options)
        assert all(f.read_bytes() == original for f, original in snapshot.items() if f != users)
        assert_preferences_only(snapshot[users], users.read_bytes())
        print(
            'PASS: mixed history order, actors, UTC, ACLs, restart, stable cursors, localized UI and no title/body disclosure'
        )

        write_legacy_records(snapshot, extra)
        check_legacy_append(binary, data, server_options)
        check_restart_and_read_failure(binary, data, server_options, extra)
        print(
            'PASS: legacy undated records, append after history reads and restart; POSIX read failure closes board access'
        )

        check_malformed_metadata(binary, data, users, config, snapshot, extra)
        print('PASS: invalid history metadata rejected without rewriting the journal')


if __name__ == '__main__':
    run(sys.argv[1])
