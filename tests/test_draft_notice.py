"""Saved-draft reminders after authentication, without changing editor/store state."""

import pathlib
import sys
import tempfile
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_ui import Menu
from test_telnet import Client as TelnetClient

JA = '保存下書きがあります'
EN = 'You have a saved draft'


def register_members(binary, board, users):
    server = Server(binary, board, members=users)
    client = Client(server.port)
    bob = Client(server.port)
    try:
        auth(client, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        client.close()
        bob.close()
        server.close()


def save_private_draft(binary, board, args):
    server = Server(binary, board, **args)
    client = Client(server.port)
    try:
        auth(client, 'alice')
        client.send(b'LANG en\n')
        assert b'en' in client.line()
        expect(client, 'PREFS SAVE', 'PREFS SAVED en OFF')
        expect(client, 'BOARD 2', 'BOARD 2 Private')
        expect(client, 'POST private-title', 'EDIT end with . or /CANCEL')
        client.send(b'private-body\n')
        expect(client, '/SAVE', 'DRAFT STORED 1')
        expect(client, '/CANCEL', 'CANCELLED')
    finally:
        client.close()
        server.close()


def check_owner_after_acl_change(binary, board, users, args, config):
    before = (users.read_bytes(), board.read_bytes())
    # ACL loss must not suppress the owner's reminder; no title/body is disclosed.
    config.write_text('1|0|all|member|Main\n2|1|u2|u2|Private\n')
    server = Server(binary, board, **args, menu=True, language='ja')
    client = Menu(server.port)
    try:
        assert EN not in client.until()
        assert EN not in client.cmd('LOGIN alice', '> ')
        out = client.cmd(PASSWORD)
        assert out.count(EN) == 1 and 'revision 1' in out and JA not in out
        assert 'private-title' not in out and 'private-body' not in out
        assert out.index('Logged in as alice') < out.index(EN) < out.index('] > ')
        assert EN not in client.cmd('ACCOUNT')  # reminder is not repeated on ordinary commands
        assert 'unavailable' in client.cmd('RESUME')  # login did not resume or switch boards
    finally:
        client.close()
        server.close()
    assert before == (users.read_bytes(), board.read_bytes())


def check_raw_login(binary, board, args):
    # Raw authentication retains one response and no unsolicited reminder.
    server = Server(binary, board, **args)
    client = Client(server.port)
    try:
        auth(client, 'alice')
        expect(client, 'PING', 'PONG')
        expect(client, 'DRAFT', 'DRAFT STORED 1')
        client.send(b'LANG ja\n')
        assert b'ja' in client.line()
        expect(client, 'PREFS SAVE', 'PREFS SAVED ja OFF')
    finally:
        client.close()
        server.close()


def check_telnet_reminders(binary, board, users, args):
    before = (users.read_bytes(), board.read_bytes())
    server = Server(binary, board, **args, menu=True, telnet=True, language='en')
    client = TelnetClient(server.port)
    try:
        client.until()
        client.cmd('LOGIN alice', b'> ')
        out = client.cmd('wrong-password')
        assert EN.encode() not in out and JA.encode() not in out
        time.sleep(1.05)
        client.cmd('LOGIN alice', b'> ')
        out = client.cmd(PASSWORD)
        assert out.count(JA.encode()) == 1 and EN.encode() not in out and '版 1'.encode() in out
        client.cmd('LOGOUT')
        time.sleep(1.05)
        client.cmd('LOGIN bob', b'> ')
        out = client.cmd(PASSWORD)
        assert JA.encode() not in out and EN.encode() not in out
    finally:
        client.close()
        server.close()
    assert before == (users.read_bytes(), board.read_bytes())


def delete_draft(binary, board, args):
    # Deletion tombstones retain a revision, but must never trigger a reminder.
    server = Server(binary, board, **args)
    client = Client(server.port)
    try:
        auth(client, 'alice')
        expect(client, 'DRAFT DELETE 1', 'DRAFT REMOVED')
    finally:
        client.close()
        server.close()


def check_deleted_draft(binary, board, args):
    server = Server(binary, board, **args, menu=True)
    client = Menu(server.port)
    try:
        client.until()
        client.cmd('LOGIN alice', '> ')
        out = client.cmd(PASSWORD)
        assert JA not in out and EN not in out
        assert 'ありません' in client.cmd('DRAFT')
    finally:
        client.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='draft-notice-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        users = directory / 'users'
        config = directory / 'boards'
        config.write_text('1|0|all|member|Main\n2|1|u1|u1|Private\n')
        args = dict(members=users, catalog=config)
        register_members(binary, board, users)
        save_private_draft(binary, board, args)
        check_owner_after_acl_change(binary, board, users, args, config)
        check_raw_login(binary, board, args)
        check_telnet_reminders(binary, board, users, args)
        delete_draft(binary, board, args)
        check_deleted_draft(binary, board, args)
        print(
            'PASS: owner-only login reminder, restored language, Japanese/English menus and Telnet, no secret contents or automatic resume'
        )
        print(
            'PASS: failed login, absent/deleted draft, ACL loss, raw compatibility and byte-identical stores on login'
        )


if __name__ == '__main__':
    run(sys.argv[1])
