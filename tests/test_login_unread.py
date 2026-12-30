import pathlib
import sys
import tempfile
import time
from test_board import Server, post
from test_runtime import Client
from test_members import auth, mark, PASSWORD
from test_catalog import switch
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient

JA = '未読記事:'
EN = 'Unread articles:'


def read_stores(data, users):
    return (
            data.read_bytes(),
            users.read_bytes(),
            pathlib.Path(str(data) + '.moderation').read_bytes(),
        )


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


def stage_unread_articles(binary, data, server_options):
    server = Server(binary, data, **server_options)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        root = post(alice, 'root', 'body')
        reply = post(alice, 'reply', 'body', root)
        hidden = post(alice, 'hidden', 'body', root)
        expect(alice, f'HIDE {hidden}', f'HIDDEN SAVED {hidden}')
        mark(bob, root)
        for board in [2, 3, 4]:
            switch(alice, board)
            post(alice, 'secret-title', 'secret-body')
        alice.send(b'LANG en\n')
        alice.line()
        expect(alice, 'PREFS SAVE', 'PREFS SAVED en OFF')
        expect(bob, 'PREFS SAVE', 'PREFS SAVED ja OFF')
        expect(alice, 'POST draft', 'EDIT end with . or /CANCEL')
        alice.send(b'draft-secret\n')
        expect(alice, '/SAVE', 'DRAFT STORED 1')
    finally:
        alice.close()
        bob.close()
        server.close()
    return reply


def check_draft_notice_order(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True, language='ja')
    client = Menu(server.port)
    try:
        assert EN not in client.until()
        assert EN not in client.cmd('LOGIN alice', '> ')
        out = client.cmd(PASSWORD)
        assert (
            out.count(EN) == 1 and 'Unread articles: 5 / Boards with unread articles: 4.' in out
        )
        assert JA not in out and 'secret-title' not in out and 'draft-secret' not in out
        assert (
            out.index('Logged in as alice')
            < out.index(EN)
            < out.index('You have a saved draft')
        )
        assert EN not in client.cmd('ACCOUNT')
    finally:
        client.close()
        server.close()


def check_telnet_login_retry(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True, telnet=True, language='en')
    client = TelnetClient(server.port)
    try:
        client.until()
        client.cmd('LOGIN bob', b'> ')
        out = client.cmd('wrong-password')
        assert EN.encode() not in out and JA.encode() not in out
        time.sleep(1.05)
        client.cmd('LOGIN bob', b'> ')
        out = client.cmd(PASSWORD)
        assert (
            out.count(JA.encode()) == 1
            and '未読記事: 2 件 / 未読のあるボード: 2。'.encode() in out
        )
        assert EN.encode() not in out
    finally:
        client.close()
        server.close()


def mark_visible_articles(binary, data, server_options, reply):
    server = Server(binary, data, **server_options)
    client = Client(server.port)
    try:
        auth(client, 'bob')
        expect(client, 'PING', 'PONG')  # raw auth has no extra response
        mark(client, reply)
        switch(client, 4)
        mark(client, 6)
    finally:
        client.close()
        server.close()


def check_zero_unread(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True)
    client = Menu(server.port)
    try:
        client.until()
        client.cmd('LOGIN bob', '> ')
        assert '未読記事: 0 件 / 未読のあるボード: 0。' in client.cmd(PASSWORD)
    finally:
        client.close()
        server.close()


def check_updated_acl_and_suspend(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True)
    client = Menu(server.port)
    try:
        client.until()
        client.cmd('LOGIN alice', '> ')
        assert 'Unread articles: 3 / Boards with unread articles: 2.' in client.cmd(PASSWORD)
        client.cmd('SUSPEND 2')
    finally:
        client.close()
        server.close()


def check_suspended_login(binary, data, server_options):
    server = Server(binary, data, **server_options, menu=True)
    client = Menu(server.port)
    try:
        client.until()
        client.cmd('LOGIN bob', '> ')
        out = client.cmd(PASSWORD)
        assert JA not in out and EN not in out
    finally:
        client.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='login-unread-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        board_catalog = directory / 'boards'
        admins = directory / 'admins'
        register_members(binary, data, users)
        board_catalog.write_text(
            '1|0|all|member|Main\n2|1|u1|u1|Private\n3|2|all|member|Child\n4|1|all|u1|Read only\n'
        )
        admins.write_text('1\n')
        server_options = dict(members=users, catalog=board_catalog, admins=admins)
        reply = stage_unread_articles(binary, data, server_options)
        snapshot = read_stores(data, users)
        check_draft_notice_order(binary, data, server_options)
        check_telnet_login_retry(binary, data, server_options)
        assert snapshot == read_stores(data, users)
        mark_visible_articles(binary, data, server_options, reply)
        check_zero_unread(binary, data, server_options)
        board_catalog.write_text(board_catalog.read_text().replace('2|1|u1|u1|', '2|1|u2|u2|'))
        check_updated_acl_and_suspend(binary, data, server_options)
        check_suspended_login(binary, data, server_options)
        print(
            'PASS: per-member visible unread totals, reply/hidden handling, ancestor ACL and read-only boards, zero counts and restart ACL changes'
        )
        print(
            'PASS: saved language, Japanese/English and Telnet, draft notice coexistence, failed/suspended login privacy, raw compatibility and unchanged stores'
        )


if __name__ == '__main__':
    run(sys.argv[1])
