"""Mail draft reminders respect authentication, owner, locale and persistence."""

import pathlib
import sys
import tempfile
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_talk import command
from test_ui import Menu
from test_telnet import Client as Telnet

JA = '保存中のメール下書きがあります'
EN = 'You have a saved mail draft'


def seed_private_drafts(binary, data, members):
    server = Server(binary, data, members=members)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        command(alice, 'POST article-secret', b'EDIT ')
        command(alice, '/SAVE', b'DRAFT STORED')
        command(alice, '/CANCEL', b'CANCELLED')
        command(alice, 'MAIL SEND bob mail-secret', b'MAIL EDIT ')
        alice.send(b'private-body\n')
        command(alice, '/SAVE', b'MAIL DRAFT SAVED')
        command(alice, '0', b'MAIL CLOSED')
        alice.send(b'LANG en\n')
        assert b'en' in alice.line()
        command(alice, 'PREFS SAVE', b'PREFS SAVED')
    finally:
        alice.close()
        bob.close()
        server.close()


def check_saved_english(binary, data, members):
    server = Server(binary, data, members=members, menu=True, language='ja')
    alice = Menu(server.port)
    try:
        assert EN not in alice.until()
        assert EN not in alice.cmd('LOGIN alice', '> ')
        out = alice.cmd(PASSWORD)
        assert (
            out.count(EN) == 1
            and JA not in out
            and 'MAIL RESUME' in out
            and 'MAIL DRAFT' in out
        ), out
        assert 'You have a saved draft' in out and 'Unread mail:' in out
        assert (
            'mail-secret' not in out
            and 'private-body' not in out
            and 'article-secret' not in out
        )
        assert EN not in alice.cmd('ACCOUNT')
    finally:
        alice.close()
        server.close()


def save_japanese_in_raw(binary, data, members):
    server = Server(binary, data, members=members)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        command(alice, 'PING', b'PONG')  # raw response stays unchanged
        alice.send(b'LANG ja\n')
        assert b'ja' in alice.line()
        command(alice, 'PREFS SAVE', b'PREFS SAVED')
    finally:
        alice.close()
        server.close()


def check_telnet_owner_notice(binary, data, members):
    server = Server(binary, data, members=members, menu=True, telnet=True, language='en')
    session = Telnet(server.port)
    try:
        session.until()
        session.cmd('LOGIN alice', b'> ')
        out = session.cmd('wrong-password')
        assert JA.encode() not in out and EN.encode() not in out
        time.sleep(1.05)
        session.cmd('LOGIN alice', b'> ')
        out = session.cmd(PASSWORD)
        assert out.count(JA.encode()) == 1 and EN.encode() not in out
        session.cmd('LOGOUT')
        time.sleep(1.05)
        session.cmd('LOGIN bob', b'> ')
        out = session.cmd(PASSWORD)
        assert JA.encode() not in out and EN.encode() not in out
    finally:
        session.close()
        server.close()


def consume_draft(binary, data, members, action):
    server = Server(binary, data, members=members)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        if action == 'send':
            command(alice, 'MAIL RESUME', b'MAIL DRAFT ')
            command(alice, '.', b'MAIL SENT')
        else:
            command(alice, 'MAIL SEND bob second', b'MAIL EDIT ')
            command(alice, '/SAVE', b'MAIL DRAFT SAVED')
            out = command(alice, 'MAIL DRAFT', b'MAIL DRAFT ')
            revision = int(out.split()[2])
            command(alice, 'MAIL DRAFT DELETE ' + str(revision), b'MAIL DRAFT DELETED')
    finally:
        alice.close()
        server.close()


def check_no_reminder(binary, data, members):
    server = Server(binary, data, members=members, menu=True)
    alice = Menu(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', '> ')
        out = alice.cmd(PASSWORD)
        assert JA not in out and EN not in out
    finally:
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='mailnotice-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        members = directory / 'members'
        seed_private_drafts(binary, data, members)

        def snapshot():
            return tuple(f.read_bytes() for f in [data, members, directory / 'members.mail'])

        before = snapshot()
        check_saved_english(binary, data, members)
        assert snapshot() == before
        save_japanese_in_raw(binary, data, members)
        before = snapshot()
        check_telnet_owner_notice(binary, data, members)
        assert snapshot() == before
        # Sent and explicitly deleted drafts must not leave a reminder.
        for action in ['send', 'delete']:
            consume_draft(binary, data, members, action)
            check_no_reminder(binary, data, members)
    print(
        'PASS: owner-only mail draft login notice, saved language, Japanese/English menu and Telnet, coexisting article/unread notices, failed-login and raw isolation, unchanged stores, no notice after send/delete'
    )


if __name__ == '__main__':
    run(sys.argv[1])
