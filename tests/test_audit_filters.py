# History filters apply to actors, preserve ACLs and survive page navigation.

from preference_assertions import assert_preferences_only

import pathlib
import struct
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect, checksum
from test_audit import history
from test_ui import Menu
from test_telnet import Client as TelnetClient
from test_list_pager import screens


def seed_public_article(binary, data, users):
    server = Server(binary, data, members=users)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name, True)
        assert post(bob, 'public', 'body') == 1
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def record_filtered_events(alice, bob, carol, guest):
    for i in range(12):
        expect(bob, f'RETITLE 1 revision-{i}', 'RETITLED 1')
    expect(alice, 'HIDE 1', 'HIDDEN SAVED 1')
    expect(alice, 'RESTORE 1', 'RESTORED 1')
    expect(carol, 'BOARD 2', 'BOARD 2 Private')
    assert post(carol, 'private', 'secret') == 2
    expect(carol, 'RETITLE 2 private-new', 'RETITLED 2')
    expect(carol, 'WITHDRAW 2 CONFIRM', 'WITHDRAW SAVED 2')
    expect(bob, 'AUDIT ARTICLE 1 ACTOR bob', 'ERR admin required')
    expect(alice, 'SUSPEND 2', 'SUSPENDED 2')
    expect(alice, 'RESUME 2', 'RESUMED 2')
    expect(guest, 'AUDIT ACTOR unknown', 'ERR admin required')


def check_actor_and_article(alice):
    rows, cursor = history(alice, 'AUDIT ARTICLE 1 ACTOR bob')
    assert [event[0] for event in rows] == list(range(12, 4, -1)) and cursor == 4
    assert all(event[2] == 2 and event[4] == 'RETITLE' and event[5] == 1 for event in rows)
    assert history(alice, 'AUDIT ACTORID 2 ARTICLE 1') == (rows, cursor)
    assert [event[0] for event in history(alice, 'AUDIT 4 ACTOR bob ARTICLE 1')[0]] == [4, 3, 2, 1]
    assert [event[0] for event in history(alice, 'AUDIT ARTICLE 1 ACTOR alice')[0]] == [14, 13]
    assert [event[0] for event in history(alice, 'AUDIT ACTOR alice')[0]] == [18, 17, 14, 13]
    assert history(alice, 'AUDIT ARTICLE 2') == ([], 0)
    assert history(alice, 'AUDIT ARTICLE 9999') == ([], 0)


def check_invalid_filters(alice):
    expect(alice, 'AUDIT ACTOR unknown', 'ERR audit filter')
    expect(alice, 'AUDIT ACTORID 999', 'ERR audit filter')
    for cmd in [
        'AUDIT ARTICLE 0',
        'AUDIT ARTICLE 2147483647',
        'AUDIT ACTOR',
        'AUDIT ACTORID 0',
        'AUDIT ACTORID 1000000',
        'AUDIT ACTORID 2 ACTOR bob',
        'AUDIT ACTORID 2 ACTORID 2',
        'AUDIT ACTOR alice ACTOR bob',
        'AUDIT ACTOR abcdefghijklmnopqrstuvwxyz1234567',
        'AUDIT 4 ACTOR bob ARTICLE',
        'AUDIT ACTOR bob ACTORID 2',
        'AUDIT ARTICLE 1 ARTICLE 2',
        'AUDIT 4294967296 ARTICLE 1',
        'AUDIT ALL ARTICLE 1',
        'AUDIT ARTICLE 1 extra',
    ]:
        expect(alice, cmd, 'ERR audit cursor')


def check_raw_filters(binary, data, server_options):
    server = Server(binary, data, **server_options)
    alice, bob, carol, guest = [Client(server.port) for _ in range(4)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name)
        record_filtered_events(alice, bob, carol, guest)
        check_actor_and_article(alice)
        check_invalid_filters(alice)
        assert history(alice, 'AUDIT ALL') == history(alice)
        saved = history(alice, 'AUDIT ARTICLE 1 ACTOR bob')
    finally:
        alice.close()
        bob.close()
        carol.close()
        guest.close()
        server.close()
    return saved


def check_menu_filters(binary, data, server_options, saved):
    server = Server(binary, data, **server_options, menu=True)
    filtered, independent = Menu(server.port), Menu(server.port)
    try:
        for client in (filtered, independent):
            client.until()
            client.cmd('LOGIN alice', '> ')
            client.cmd(PASSWORD)
        view = filtered.cmd('AUDIT ARTICLE 1 ACTOR bob')
        assert '絞り込み: 記事 #1' in view and '操作者ID 2' in view and '#12 ' in view
        assert '#4 ' in filtered.cmd('+') and '#1 ' in filtered.cmd('1')
        assert '#12 ' in filtered.cmd('AUDIT REFRESH') and '#18 ' not in filtered.cmd(
            'AUDIT REFRESH'
        )
        assert '#18 ' in independent.cmd('AUDIT REFRESH')  # Filters are session-local.
        assert '見つかりません' in filtered.cmd('AUDIT ACTOR unknown')
        assert '#12 ' in filtered.cmd(
            'AUDIT REFRESH'
        )  # Rejected query preserves the previous view.
        filtered.cmd('LANG en')
        filtered.cmd('PAGER SIZE 80 8')
        filtered.cmd('PAGER ON')
        out, count = screens(filtered, 'AUDIT REFRESH')
        assert count > 1 and b'Filter: Article #1' in out and b'Actor ID 2' in out
        filtered.cmd('PAGER OFF')
        assert '#4 ' in filtered.cmd('+')
        assert '#18 ' in filtered.cmd('AUDIT ALL')
        filtered.cmd('RAW', 'RAW\r\n')
        assert history(filtered, 'AUDIT ARTICLE 1 ACTOR bob') == saved
    finally:
        filtered.close()
        independent.close()
        server.close()


def check_telnet_filters(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True, telnet=True, language='en')
    alice = TelnetClient(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        assert b'Filter: Actor ID 2' in alice.cmd('AUDIT ACTOR bob')
        assert b'#4 ' in alice.cmd('+') and b'#12 ' in alice.cmd('audit refresh')
    finally:
        alice.close()
        server.close()


def write_sparse_history(directory):
    # A full page scan with no matching actor must still return a continuation.
    fixture = bytearray(b'RTMOD001')
    for seq in range(1, 301):
        row = bytearray(32)
        row[0] = ord('M')
        row[1] = seq % 2
        struct.pack_into('<IIIIQ', row, 4, seq, 1, 1, 2 if seq == 1 else 1, 1700000000 + seq)
        row[28:] = checksum(row)
        fixture += row
    (directory / 'data.moderation').write_bytes(fixture)


def check_filtered_continuation(binary, data, server_options):
    server = Server(binary, data, **server_options)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        rows, cursor = history(alice, 'AUDIT ACTOR bob')
        assert rows == [] and cursor == 58
        collected = []
        while cursor:
            rows, next_id = history(alice, f'AUDIT {cursor} ACTOR bob')
            assert next_id < cursor
            collected += rows
            cursor = next_id
        assert len(collected) == 13 and all(event[2] == 2 for event in collected)
    finally:
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='audit-filters-') as d:
        directory = pathlib.Path(d)
        data, users, admins, config = [directory / n for n in ('data', 'users', 'admins', 'config')]
        seed_public_article(binary, data, users)
        admins.write_text('1\n3\n')
        config.write_text('1|0|all|member|Public\n2|0|u3|u3|Private\n')
        server_options = dict(members=users, admins=admins, catalog=config)
        saved = check_raw_filters(binary, data, server_options)
        snapshot = {
            f: f.read_bytes()
            for f in (data, users, directory / 'data.extras', directory / 'data.moderation')
        }
        check_menu_filters(binary, data, server_options, saved)
        check_telnet_filters(binary, data, server_options)
        assert all(f.read_bytes() == original for f, original in snapshot.items() if f != users)
        assert_preferences_only(snapshot[users], users.read_bytes())
        print(
            'PASS: combined article/actor filters, actor vs target, ACLs, invalid queries, session isolation, paging, languages, Telnet and restart'
        )

        write_sparse_history(directory)
        check_filtered_continuation(binary, data, server_options)
        print('PASS: bounded scan returns an empty page with a usable filtered continuation')


if __name__ == '__main__':
    run(sys.argv[1])
