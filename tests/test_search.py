import pathlib
import sys
import tempfile
import time
from test_runtime import Client
from test_board import Server, post
from test_members import auth, unread
from test_notes import page
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient


def results(c, query):
    rows = []
    cursor = 0
    while True:
        header, part, cursor = page(
            c, 'SEARCH ' + query if not cursor else f'SEARCHFROM {cursor} {query}'
        )
        assert header == ('SEARCH ' + query).encode()
        rows += part
        if not cursor:
            return rows


def ids(rows):
    return [int(r.split()[0]) for r in rows]


def register_members(binary, data, users):
    server = Server(binary, data, members=users)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        server.close()


def seed_search_index(binary, data, users, config):
    server = Server(binary, data, members=users, catalog=config)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        assert results(alice, 'empty') == []
        for i in range(12):
            post(alice, f'日本語 title {i}', 'needle body' if i % 2 else 'ordinary')
        assert post(alice, 'reply', 'needle body', 1) == 13
        expect(bob, 'BOARD 2', 'BOARD 2 Private')
        assert post(bob, 'private needle', 'secret contents') == 14
        for i in range(260):
            post(bob, 'private filler', 'no match')
        expect(bob, 'BOARD 1', 'BOARD 1 Public')
        assert post(bob, 'last needle', 'tail') == 275
    finally:
        alice.close()
        bob.close()
        server.close()


def check_literal_matches(alice, guest):
    rows = results(alice, 'needle')
    assert ids(rows) == [4, 6, 8, 10, 12, 13, 275]
    assert b'private' not in b'\n'.join(rows) and b'contents' not in b'\n'.join(rows)
    assert ids(results(guest, '日本語')) == [1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12]
    assert results(alice, 'Needle') == [] and ids(results(alice, 'needle body')) == [
        4,
        6,
        8,
        10,
        12,
        13,
    ]
    assert ids(results(alice, '12')) == [] and ids(results(alice, 'title 11')) == [12]


def check_invalid_queries(alice):
    for command, error in [
        ('SEARCH', 'ERR search query'),
        ('SEARCH ' + ('x' * 81), 'ERR search query'),
        ('SEARCH a\tb', 'ERR search query'),
        ('SEARCHFROM 0 needle', 'ERR search cursor'),
        ('SEARCHFROM 10001 needle', 'ERR search cursor'),
        ('SEARCHFROM 999999999 needle', 'ERR search cursor'),
        ('SEARCHFROM 2', 'ERR search cursor'),
    ]:
        expect(alice, command, error)


def check_board_scope(alice, bob, before):
    expect(alice, 'BOARD 2', 'ERR board unavailable')
    assert ids(results(alice, 'needle')) == [4, 6, 8, 10, 12, 13, 275]
    expect(bob, 'BOARD 2', 'BOARD 2 Private')
    assert ids(results(bob, 'needle')) == [14]
    assert unread(alice) == before


def check_index_gaps(alice, guest):
    # FTS skips nonmatches; ACL checks still filter each candidate.
    header, rows, cursor = page(guest, 'SEARCHFROM 15 needle')
    assert ids(rows) == [275] and cursor == 0
    start = time.monotonic()
    expect(alice, 'PING', 'PONG')
    assert time.monotonic() - start < 1
    assert ids(page(guest, 'SEARCHFROM 271 needle')[1]) == [275]


def check_visibility_changes(alice, guest):
    # Visibility is checked anew on every page, and restore makes a match searchable again.
    expect(alice, 'RESTORE 2', 'RESTORED 2')
    assert 2 in ids(results(guest, 'needle'))
    expect(alice, 'HIDE 2', 'HIDDEN SAVED 2')
    assert 2 not in ids(results(alice, 'needle'))


def check_raw_search(binary, data, users, config, admins):
    server = Server(binary, data, members=users, catalog=config, admins=admins)
    alice, bob, guest = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        expect(alice, 'HIDE 2', 'HIDDEN SAVED 2')
        before = unread(alice)
        check_literal_matches(alice, guest)
        check_invalid_queries(alice)
        check_board_scope(alice, bob, before)
        check_index_gaps(alice, guest)
        check_visibility_changes(alice, guest)
    finally:
        alice.close()
        bob.close()
        guest.close()
        server.close()


def check_menu_pagination(binary, data, users, config, admins):
    server = Server(binary, data, members=users, catalog=config, admins=admins, menu=True)
    first, second = Menu(server.port), Menu(server.port)
    try:
        first.until()
        second.until()
        assert '検索語' in first.cmd('SEARCH', '> ')
        assert '取り消しました' in first.cmd('/CANCEL')
        first.cmd('SEARCH', '> ')
        out = first.cmd('日本語')
        assert '検索結果' in out and '次ページ' in out
        second.cmd('LANG en')
        assert 'Search results' in second.cmd('SEARCH needle')
        first.cmd('LANG en')
        out = first.cmd('+')
        assert 'title 9' in out and 'Search results' in out
        assert 'Article #13' in first.cmd('13')
        assert 'Reply tree' in first.cmd('TREE')
        assert 'Search results' in second.cmd('SEARCH needle')
    finally:
        first.close()
        second.close()
        server.close()


def check_telnet_search(binary, data, users, config, admins):
    server = Server(
        binary,
        data,
        members=users,
        catalog=config,
        admins=admins,
        menu=True,
        telnet=True,
        language='en',
    )
    client = TelnetClient(server.port)
    try:
        client.until()
        assert b'Search text' in client.cmd('SEARCH', b'> ')
        out = client.cmd('needle')
        assert b'Search results' in out and b'last needle' in out
        assert b'Article #275' in client.cmd('275')
    finally:
        client.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='search-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        config = directory / 'boards'
        admins = directory / 'admins'
        config.write_text('1|0|all|member|Public\n2|1|u2|u2|Private\n', encoding='utf-8')
        register_members(binary, data, users)
        seed_search_index(binary, data, users, config)
        admins.write_text('1\n')
        check_raw_search(binary, data, users, config, admins)
        snapshot = {
            path: path.read_bytes() for path in [data, users, directory / 'data.moderation']
        }
        print(
            'PASS: title/body UTF-8 literal matching, replies, guest search, case sensitivity, board isolation, hidden exclusion and restore'
        )
        print(
            'PASS: bounded candidate scans, indexed gaps, invalid input, connection isolation and unchanged unread state'
        )
        check_menu_pagination(binary, data, users, config, admins)
        check_telnet_search(binary, data, users, config, admins)
        for path, raw in snapshot.items():
            assert path.read_bytes() == raw, path
        print(
            'PASS: restart, Japanese/English menus, per-session query pagination, result-to-article/tree navigation, Telnet and byte-identical stores'
        )


if __name__ == '__main__':
    run(sys.argv[1])
