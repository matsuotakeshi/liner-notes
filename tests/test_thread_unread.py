import pathlib
import sys
import tempfile
import re
from test_board import Server, post, read
from test_board_unread import register_readers, store_snapshot
from test_runtime import Client
from test_members import auth, mark, PASSWORD
from test_notes import page
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient


def counts(c):
    result = {}
    cursor = 1
    while cursor:
        _, rows, cursor = page(c, f'NOTES {cursor}')
        for row in rows:
            if row.startswith(b'HIDDEN '):
                continue
            m = re.match(rb'#(\d+) replies=\d+ latest=\d+ updated=\S+ unread=(\d+|-) ', row)
            assert m, row
            result[int(m[1])] = None if m[2] == b'-' else int(m[2])
    return result


def create_threads(alice, guest):
    assert counts(alice) == {}
    root = post(alice, 'topic', 'body')
    child = post(alice, 'reply', 'body', root)
    deep = post(alice, 'deep', 'body', child)
    other = [post(alice, f'other-{i}', 'body') for i in range(6)]
    assert counts(alice)[root] == 3 and len(counts(alice)) == 7
    assert set(counts(guest).values()) == {None}
    return root, child, deep, other


def check_reply_counts(alice, bob, root, child, deep, other):
    read(bob, root)
    assert counts(bob)[root] == 3
    mark(bob, child)
    assert counts(bob)[root] == 2 and counts(alice)[root] == 3
    expect(alice, f'HIDE {deep}', f'HIDDEN SAVED {deep}')
    assert counts(alice)[root] == 2 and counts(bob)[root] == 1
    expect(alice, f'RESTORE {deep}', f'RESTORED {deep}')
    assert counts(bob)[root] == 2
    mark(bob, child, False)
    assert counts(bob)[root] == 3
    for i in [root, child, deep]:
        mark(bob, i)
    assert counts(bob)[root] == 0 and counts(bob)[other[0]] == 1


def check_hidden_root(alice, bob, root):
    expect(alice, f'HIDE {root}', f'HIDDEN SAVED {root}')
    assert root not in counts(alice)
    _, rows, _ = page(alice, 'NOTES')
    assert rows and all(
        not row.startswith((b'HIDDEN ', f'#{root} '.encode())) for row in rows
    )
    expect(alice, f'RESTORE {root}', f'RESTORED {root}')
    assert counts(bob)[root] == 0


def check_raw_threads(binary, data, settings):
    server = Server(binary, data, **settings)
    alice, bob, guest = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        root, child, deep, other = create_threads(alice, guest)
        check_reply_counts(alice, bob, root, child, deep, other)
        check_hidden_root(alice, bob, root)
    finally:
        alice.close()
        bob.close()
        guest.close()
        server.close()


def check_japanese_threads(binary, data, settings):
    server = Server(binary, data, **settings, menu=True)
    terminal = Menu(server.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN bob', '> ')
        terminal.cmd(PASSWORD)
        out = terminal.cmd('NOTES')
        assert '未読: 0' in out and '未読: 1' in out and 'unread=' not in out
        assert 'other-5' in terminal.cmd('+')
    finally:
        terminal.close()
        server.close()


def check_telnet_threads(binary, data, settings):
    server = Server(binary, data, **settings, menu=True, telnet=True, language='en')
    terminal = TelnetClient(server.port)
    try:
        terminal.until()
        assert b'Unread: -' in terminal.cmd('NOTES')
        terminal.cmd('LOGIN alice', b'> ')
        terminal.cmd(PASSWORD)
        assert b'Unread: 3' in terminal.cmd('NOTES')
    finally:
        terminal.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='thread-unread-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        admins = directory / 'admins'
        register_readers(binary, data, users)
        admins.write_text('1\n')
        settings = dict(members=users, admins=admins)
        check_raw_threads(binary, data, settings)
        snapshot = store_snapshot(data, users)
        check_japanese_threads(binary, data, settings)
        check_telnet_threads(binary, data, settings)
        assert snapshot == store_snapshot(data, users)
        print(
            'PASS: parent/reply/deep counts, member isolation, explicit read state, hidden/restore, hidden parent placeholder, guests and multiple pages'
        )
        print(
            'PASS: restart, Japanese/English menus and Telnet, no implicit acknowledgement and byte-identical stores'
        )


if __name__ == '__main__':
    run(sys.argv[1])
