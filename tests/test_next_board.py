import pathlib
import sys
import tempfile
from test_board import Server, post, read
from test_board_unread import register_readers, store_snapshot
from test_runtime import Client
from test_members import auth, mark, PASSWORD
from test_catalog import switch
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient


def prepare_catalog(config, admins):
    # Display order is 1,2,5,3,4, not numeric ID order.
    config.write_text(
        '1|0|all|member|Main\n2|1|all|member|Second\n3|1|all|u1|Read only for bob\n4|1|u1|u1|Private\n5|2|all|member|Child\n'
    )
    admins.write_text('1\n')


def check_board_order(alice, bob):
    articles = {}
    for board in [1, 2, 3, 4, 5]:
        switch(alice, board)
        articles[board] = post(alice, f'note-{board}', 'body')
    expect(bob, 'NEXTBOARD', 'BOARD 2 Second')
    expect(bob, 'NEXTBOARD', 'BOARD 5 Child')
    expect(bob, 'NEXTBOARD', 'BOARD 3 Read only for bob')
    expect(bob, 'NEXTBOARD', 'BOARD 1 Main')
    return articles


def check_hidden_and_seen(alice, bob, articles):
    # Another member's seen state does not affect bob; hidden articles do.
    switch(alice, 2)
    mark(alice, articles[2])
    expect(alice, f'HIDE {articles[2]}', f'HIDDEN SAVED {articles[2]}')
    expect(bob, 'NEXTBOARD', 'BOARD 5 Child')
    expect(alice, f'RESTORE {articles[2]}', f'RESTORED {articles[2]}')
    switch(bob, 1)
    expect(bob, 'NEXTBOARD', 'BOARD 2 Second')
    switch(alice, 1)
    expect(alice, 'NEXTBOARD', 'BOARD 5 Child')


def check_current_article(bob, articles):
    for board in [2, 5, 3]:
        switch(bob, board)
        mark(bob, articles[board])
    switch(bob, 1)
    read(bob, articles[1])
    expect(bob, 'NEXTBOARD', 'NEXTBOARD NONE')
    expect(bob, 'SEEN', f'SEEN {articles[1]}')  # no target retains current article
    expect(bob, 'NEXTBOARD', 'NEXTBOARD NONE')
    switch(bob, 2)
    mark(bob, articles[2], False)
    switch(bob, 1)
    expect(bob, 'NEXTBOARD', 'BOARD 2 Second')
    expect(bob, 'SEEN', 'ERR no article')


def check_raw_navigation(binary, data, settings):
    server = Server(binary, data, **settings)
    alice, bob, guest = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        expect(guest, 'NEXTBOARD', 'ERR login required')
        expect(bob, 'NEXTBOARD', 'NEXTBOARD NONE')
        articles = check_board_order(alice, bob)
        check_hidden_and_seen(alice, bob, articles)
        check_current_article(bob, articles)
    finally:
        alice.close()
        bob.close()
        guest.close()
        server.close()


def check_japanese_navigation(binary, data, settings):
    server = Server(binary, data, **settings, menu=True)
    terminal = Menu(server.port)
    try:
        assert 'B ' in terminal.until()
        terminal.cmd('LOGIN bob', '> ')
        terminal.cmd(PASSWORD)
        out = terminal.cmd('nextboard')
        assert 'Second' in out and 'note-2' in out
        assert '他のボードに未読記事はありません' in terminal.cmd('NEXTBOARD')
    finally:
        terminal.close()
        server.close()


def check_telnet_navigation(binary, data, settings):
    server = Server(binary, data, **settings, menu=True, telnet=True, language='en')
    terminal = TelnetClient(server.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN bob', b'> ')
        terminal.cmd(PASSWORD)
        out = terminal.cmd('NEXTBOARD')
        assert b'Second' in out and b'note-2' in out
        assert b'No other board has unread articles' in terminal.cmd('NEXTBOARD')
    finally:
        terminal.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='next-board-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        config = directory / 'boards'
        admins = directory / 'admins'
        register_readers(binary, data, users)
        prepare_catalog(config, admins)
        settings = dict(members=users, catalog=config, admins=admins)
        check_raw_navigation(binary, data, settings)
        snapshot = store_snapshot(data, users)
        check_japanese_navigation(binary, data, settings)
        check_telnet_navigation(binary, data, settings)
        assert snapshot == store_snapshot(data, users)
        print(
            'PASS: hierarchy order, wraparound, skip current/seen/hidden/inaccessible boards, read-only destination and per-member isolation'
        )
        print(
            'PASS: no-target state retention, successful selection reset, guest rejection, restart, Japanese/English menus and Telnet; stores unchanged'
        )


if __name__ == '__main__':
    run(sys.argv[1])
