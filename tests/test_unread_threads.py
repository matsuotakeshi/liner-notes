from preference_assertions import assert_preferences_only
import pathlib
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, mark, PASSWORD
from test_notes import page
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient
from test_list_pager import screens


def filtered(c):
    ids = []
    cursor = 1
    while cursor:
        h, rows, cursor = page(c, f'NOTES UNREAD {cursor}')
        assert h.startswith(b'NOTES UNREAD ')
        ids.extend(int(row.split()[0][1:]) for row in rows)
    return ids


def register_admin(binary, data, users, admins):
    server = Server(binary, data, members=users)
    alice = Client(server.port)
    try:
        auth(alice, 'alice', True)
    finally:
        alice.close()
        server.close()
    admins.write_text('1\n')


def check_deep_reply(alice, bob):
    roots = [post(alice, f'topic-{i}', 'body') for i in range(8)]
    child = post(alice, 'reply', 'body', roots[0])
    deep = post(alice, 'deep', 'body', child)
    mark(alice, roots[0])
    mark(alice, child)
    mark(alice, roots[1])
    assert filtered(alice) == [roots[0]] + roots[2:] and filtered(bob) == roots
    h, rows, cursor = page(alice, 'NOTES UNREAD')
    assert h == b'NOTES UNREAD 7' and len(rows) == 5 and cursor == 7
    return roots, child, deep


def check_hidden_articles(alice, roots, deep):
    expect(alice, f'HIDE {deep}', f'HIDDEN SAVED {deep}')
    assert filtered(alice) == roots[2:]
    expect(alice, f'RESTORE {deep}', f'RESTORED {deep}')
    assert filtered(alice)[0] == roots[0]
    expect(alice, f'HIDE {roots[2]}', f'HIDDEN SAVED {roots[2]}')
    assert roots[2] not in filtered(alice)
    expect(alice, f'RESTORE {roots[2]}', f'RESTORED {roots[2]}')


def check_unread_membership(binary, data, server_options):
    server = Server(binary, data, **server_options)
    alice, bob, guest = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob', True)
        expect(guest, 'NOTES UNREAD', 'ERR login required')
        assert filtered(alice) == []
        roots, child, deep = check_deep_reply(alice, bob)
        check_hidden_articles(alice, roots, deep)
        expect(alice, 'NOTES UNREAD 0', 'ERR article number')
        expect(alice, 'NOTES UNREAD 1 extra', 'ERR article number')
        read(alice, roots[0])
        filtered(alice)
        expect(alice, 'SEEN', f'SEEN {roots[0]}')
    finally:
        alice.close()
        bob.close()
        guest.close()
        server.close()
    return roots, child, deep


def check_menu_selection(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True, language='en')
    alice = Menu(server.port)
    guest = Menu(server.port)
    try:
        alice.until()
        guest.until()
        alice.cmd('LOGIN alice', '> ')
        alice.cmd(PASSWORD)
        out = alice.cmd('NOTES UNREAD')
        assert 'Threads with unread articles: 7' in out and 'topic-1' not in out
        out = alice.cmd('+')
        assert 'topic-6' in out and 'topic-7' in out and 'unread articles' in out
        assert 'topic-1' in alice.cmd('NOTES')
        assert 'topic-1' in guest.cmd('NOTES')  # independent guest session
        alice.cmd('PAGER SIZE 80 7')
        alice.cmd('PAGER ON')
        out, screen_count = screens(alice, 'NOTES UNREAD')
        assert screen_count > 1 and b'topic-1' not in out
        out, screen_count = screens(alice, '+')
        assert b'topic-7' in out
        alice.cmd('PAGER OFF')
        alice.cmd('LANG ja')
        assert '未読のあるスレッド' in alice.cmd('notes unread')
        assert 'topic-0' in alice.cmd('1')  # filtered numeric selection reads an article
    finally:
        alice.close()
        guest.close()
        server.close()


def check_telnet_pages(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True, telnet=True, language='en')
    alice = TelnetClient(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        alice.cmd('LANG en')
        alice.cmd('PAGER OFF')
        assert b'Threads with unread articles: 7' in alice.cmd('NOTES UNREAD')
        assert b'topic-7' in alice.cmd('+')
        assert b'topic-1' in alice.cmd('NOTES')
    finally:
        alice.close()
        server.close()


def check_all_seen(binary, data, server_options, roots, child, deep):
    server = Server(binary, data, **server_options)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        for i in roots + [child, deep]:
            mark(alice, i)
        assert page(alice, 'NOTES UNREAD') == (b'NOTES UNREAD 0', [], 0)
        assert len(page(alice, 'NOTES')[1]) == 5
    finally:
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='unread-threads-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        admins = directory / 'admins'
        register_admin(binary, data, users, admins)
        server_options = dict(members=users, admins=admins)
        roots, child, deep = check_unread_membership(binary, data, server_options)
        snapshot = (
            data.read_bytes(),
            users.read_bytes(),
            pathlib.Path(str(data) + '.moderation').read_bytes(),
        )
        check_menu_selection(binary, data, server_options)
        check_telnet_pages(binary, data, server_options)
        assert (
            snapshot[0] == data.read_bytes()
            and snapshot[2] == pathlib.Path(str(data) + '.moderation').read_bytes()
        )
        assert_preferences_only(snapshot[1], users.read_bytes())
        check_all_seen(binary, data, server_options, roots, child, deep)
        print(
            'PASS: unread-only membership, deep replies, per-member isolation, hide/restore, hidden roots, empty/all-seen, strict cursor and retained current article'
        )
        print(
            'PASS: filtered pagination, N resets, independent sessions, Japanese/English, PAGER ON/OFF, numeric selection, Telnet and byte-identical stores'
        )


if __name__ == '__main__':
    run(sys.argv[1])
