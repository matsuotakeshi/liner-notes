import pathlib
import sys
import tempfile
import re
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, mark, PASSWORD
from test_catalog import boards, switch
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient


def counts(c):
    result = {}
    for row in boards(c):
        m = re.match(rb"\s*#(\d+) parent=\d+ depth=\d+ write=(?:yes|no) unread=(\d+|-) ", row)
        assert m, row
        result[int(m[1])] = None if m[2] == b'-' else int(m[2])
    return result


def register_readers(binary, data, users):
    server = Server(binary, data, members=users)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        server.close()


def store_snapshot(data, users):
    return (
        data.read_bytes(),
        users.read_bytes(),
        pathlib.Path(str(data) + '.moderation').read_bytes(),
    )


def prepare_catalog(config, admins):
    config.write_text(
        '1|0|all|member|Main\n2|1|u1|u1|Private\n3|2|all|member|Private child\n'
        + ''.join(f'{i}|1|all|member|Board-{i}\n' for i in range(4, 12))
    )
    admins.write_text('1\n')


def check_reply_counts(alice, bob):
    assert set(counts(alice).values()) == {0}
    parent = post(alice, 'parent', 'body')
    reply = post(alice, 'reply', 'body', parent)
    assert counts(alice)[1] == 2 and counts(bob)[1] == 2
    read(bob, parent)
    assert counts(bob)[1] == 2  # reading alone is not acknowledgement
    mark(bob, parent)
    assert counts(bob)[1] == 1 and counts(alice)[1] == 2
    mark(bob, parent, False)
    assert counts(bob)[1] == 2
    expect(alice, f'HIDE {reply}', f'HIDDEN SAVED {reply}')
    assert counts(alice)[1] == 1 and counts(bob)[1] == 1
    expect(alice, f'RESTORE {reply}', f'RESTORED {reply}')
    assert counts(bob)[1] == 2
    return parent, reply


def check_board_visibility(alice, bob, guest):
    switch(alice, 2)
    post(alice, 'private', 'secret')
    switch(alice, 3)
    post(alice, 'child', 'secret')
    switch(alice, 11)
    post(alice, 'last', 'body')
    alice_counts = counts(alice)
    assert (
        alice_counts[1] == 2
        and alice_counts[2] == 1
        and alice_counts[3] == 1
        and alice_counts[11] == 1
    )
    assert 2 not in counts(bob) and 3 not in counts(bob)
    guest_counts = counts(guest)
    assert 2 not in guest_counts and 3 not in guest_counts and set(guest_counts.values()) == {None}
    assert len(alice_counts) == 11 and len(counts(bob)) == 9  # crosses raw result page boundary


def acknowledge_thread(bob, parent, reply):
    switch(bob, 1)
    mark(bob, parent)
    mark(bob, reply)
    assert counts(bob)[1] == 0


def check_raw_counts(binary, data, settings):
    server = Server(binary, data, **settings)
    alice, bob, guest = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        parent, reply = check_reply_counts(alice, bob)
        check_board_visibility(alice, bob, guest)
        acknowledge_thread(bob, parent, reply)
    finally:
        alice.close()
        bob.close()
        guest.close()
        server.close()


def check_japanese_counts(binary, data, settings):
    server = Server(binary, data, **settings, menu=True)
    terminal = Menu(server.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN bob', '> ')
        terminal.cmd(PASSWORD)
        out = terminal.cmd('BOARDS')
        assert '未読: 0' in out and 'unread=' not in out and 'Private' not in out
        out = terminal.cmd('+')
        assert 'Board-11' in out and '未読: 1' in out
    finally:
        terminal.close()
        server.close()


def check_telnet_counts(binary, data, settings):
    server = Server(binary, data, **settings, menu=True, telnet=True, language='en')
    terminal = TelnetClient(server.port)
    try:
        terminal.until()
        assert b'Unread: -' in terminal.cmd('BOARDS')
        terminal.cmd('LOGIN alice', b'> ')
        terminal.cmd(PASSWORD)
        out = terminal.cmd('BOARDS')
        assert b'Unread: 2' in out and b'Unread: 1' in out and b'unread=' not in out
    finally:
        terminal.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='board-unread-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        config = directory / 'boards'
        admins = directory / 'admins'
        register_readers(binary, data, users)
        prepare_catalog(config, admins)
        settings = dict(members=users, catalog=config, admins=admins)
        check_raw_counts(binary, data, settings)
        snapshot = store_snapshot(data, users)
        # Restart preserves per-member counts; plain menu and Telnet use localized labels.
        check_japanese_counts(binary, data, settings)
        check_telnet_counts(binary, data, settings)
        assert snapshot == store_snapshot(data, users)
        print(
            'PASS: per-member counts, replies, explicit SEEN/UNSEEN, hidden/restore, direct-board totals, ACL inheritance, guests and multiple result pages'
        )
        print(
            'PASS: restart, Japanese/English menus and Telnet, localized counts and byte-identical article/member/moderation stores'
        )


if __name__ == '__main__':
    run(sys.argv[1])
