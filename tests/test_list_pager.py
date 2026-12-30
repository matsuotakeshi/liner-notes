from preference_assertions import assert_preferences_only
import pathlib
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient
from test_pager import command, MORE, JA


def screens(c, text):
    out, end = command(c, text)
    result = out.replace(MORE, b'').replace(JA, b'')
    count = 1
    while end in (MORE, JA):
        out, end = command(c, '')
        result += out.replace(MORE, b'').replace(JA, b'')
        count += 1
        assert count < 150
    return result, count


def seed_lists(binary, board, users, config):
    config.write_text(
        '1|0|all|member|Main\n'
        + ''.join(f'{i}|1|all|member|Board-{i:02d}\n' for i in range(2, 13))
    )
    server = Server(binary, board, members=users, catalog=config)
    reader = Client(server.port)
    try:
        auth(reader, 'alice', True)
        for i in range(12):
            post(reader, f'note-{i:02d} 日本語', 'body')
        for i in range(12):
            post(reader, f'reply-{i:02d} 日本語', 'body', 1)
        expect(reader, 'PAGER ON', 'PAGER ON')
        expect(reader, 'PREFS SAVE', 'PREFS SAVED ja ON')
        for i in range(9):
            member = Client(server.port)
            try:
                auth(member, f'user{i}', True)
            finally:
                member.close()
    finally:
        reader.close()
        server.close()


def seed_moderation(binary, board, users, config, admins):
    admins.write_text('1\n')
    server = Server(binary, board, members=users, catalog=config, admins=admins)
    reader = Client(server.port)
    try:
        auth(reader, 'alice')
        for i in range(6):
            expect(reader, 'HIDE 24', 'HIDDEN SAVED 24')
            expect(reader, 'RESTORE 24', 'RESTORED 24')
    finally:
        reader.close()
        server.close()


def check_result_pages(reader):
    for cmd, token, total in [
        ('NOTES', 'note-', 12),
        ('TREE 1', 'reply-', 12),
        ('SEARCH 日本語', 'note-', 12),
        ('LIST', 'reply-', 12),
        ('UNREAD', 'reply-', 12),
        ('BOARDS', 'Board-', 11),
        ('MEMBERS', 'user', 9),
        ('AUDIT', 'Actor', 12),
    ]:
        out, page_count = screens(reader, cmd)
        assert page_count > 1, (cmd, page_count)
        all_results = out
        while b'+: Next page' in out:
            out, page_count = screens(reader, '+')
            all_results += out
        assert all_results.count(token.encode()) == total, (cmd, all_results)


def check_cancel_and_selection(reader, other):
    assert 'note-04' in other.cmd('NOTES')
    command(reader, 'NOTES')
    out, end = command(reader, '+')
    assert end == MORE
    assert 'PONG' in other.cmd('PING')
    command(reader, 'Q')
    out, page_count = screens(reader, '+')
    assert b'note-05' in out
    # Selection after cancelling a screen still refers to an article, not a screen number.
    command(reader, 'SEARCH 日本語')
    command(reader, 'Q')
    out, page_count = screens(reader, '13')
    assert b'Article #13' in out
    out, page_count = screens(reader, 'TREE')
    assert b'Reply tree' in out


def check_pager_modes(reader):
    command(reader, 'NOTES')
    out, end = command(reader, 'OFF')
    assert end == b'] > ' and b'note-04' in out
    assert 'OFF' in reader.cmd('PAGER')
    assert 'note-04' in reader.cmd('NOTES')
    reader.cmd('PAGER ON')
    reader.cmd('LANG ja')
    out, end = command(reader, 'BOARDS')
    assert end == JA
    command(reader, 'Q')
    reader.cmd('RAW', 'RAW\r\n')
    reader.send(b'NOTES\n')
    raw = reader.until('END NEXT 6\r\n')
    assert 'note-04' in raw and 'Enter/止' not in raw


def check_narrow_search(reader):
    reader.cmd('MENU')
    reader.cmd('PAGER OFF')
    reader.cmd('PAGER SIZE 20 5')
    reader.cmd('PAGER ON')
    out, page_count = screens(reader, 'SEARCH 日本語')
    assert page_count > 2
    assert '日本語' in out.decode().replace('\r\n', '')


def check_menu_lists(binary, board, users, config, admins):
    server = Server(
        binary, board, members=users, catalog=config, admins=admins, menu=True, language='en'
    )
    reader, other = Menu(server.port), Menu(server.port)
    try:
        reader.until()
        other.until()
        reader.cmd('LOGIN alice', '> ')
        reader.cmd(PASSWORD)
        reader.cmd('LANG en')
        reader.cmd('PAGER SIZE 80 7')
        check_result_pages(reader)
        check_cancel_and_selection(reader, other)
        check_pager_modes(reader)
        check_narrow_search(reader)
    finally:
        reader.close()
        other.close()
        server.close()


def check_telnet_resize(binary, board, users, config, admins):
    server = Server(
        binary,
        board,
        members=users,
        catalog=config,
        admins=admins,
        menu=True,
        telnet=True,
        language='en',
    )
    reader = TelnetClient(server.port)
    try:
        reader.until()
        reader.cmd('PAGER ON')
        reader.send(bytes([255, 250, 31, 0, 80, 0, 7, 255, 240]))
        out, end = command(reader, 'NOTES')
        assert end == MORE
        reader.send(bytes([255, 250, 31, 0, 80, 0, 60, 255, 240]))
        out, end = command(reader, '')
        assert end == b'] > ' and b'note-04' in out
        out, page_count = screens(reader, '+')
        assert b'note-05' in out
    finally:
        reader.close()
        server.close()


def check_saved_records(snapshot, users):
    for f, raw in snapshot.items():
        if f == users:
            assert_preferences_only(raw, f.read_bytes())
        else:
            assert f.read_bytes() == raw


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='list-pager-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        users = directory / 'users'
        admins = directory / 'admins'
        config = directory / 'boards'
        seed_lists(binary, board, users, config)
        seed_moderation(binary, board, users, config, admins)
        snapshot = {f: f.read_bytes() for f in [board, users, directory / 'board.moderation']}
        check_menu_lists(binary, board, users, config, admins)
        print(
            'PASS: all eight list types, screen/result pagination, saved preference, cancel/select/tree, OFF, Japanese and raw bypass'
        )
        check_telnet_resize(binary, board, users, config, admins)
        check_saved_records(snapshot, users)
        print(
            'PASS: Telnet resize during list display, continuation cursor and byte-identical article/member/moderation files'
        )


if __name__ == '__main__':
    run(sys.argv[1])
