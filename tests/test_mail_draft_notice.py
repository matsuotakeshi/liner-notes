"""Mail draft reminders respect authentication, owner, locale and persistence."""

from contextlib import closing
import pathlib
import sys
import tempfile
from member_fixture import check_other_member_notices, login_with_hidden_notice, retry_telnet_login
from connection_fixture import connected_clients, station_client
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from chat_fixture import command
from test_ui import Menu
from test_telnet import Client as Telnet

JA = '保存中のメール下書きがあります'
EN = 'You have a saved mail draft'


def seed_private_drafts(binary, data, members):
    with (
        closing(Server(binary, data, members=members)) as server,
        connected_clients(Client, server.port, 2) as (alice, bob),
    ):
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


def check_saved_english(binary, data, members):
    with station_client(
        Server(binary, data, members=members, menu=True, language='ja'), Menu
    ) as alice:
        out = login_with_hidden_notice(alice, 'alice', PASSWORD, EN)
        assert (
            out.count(EN) == 1 and JA not in out and 'MAIL RESUME' in out and 'MAIL DRAFT' in out
        ), out
        assert 'You have a saved draft' in out and 'Unread mail:' in out
        assert (
            'mail-secret' not in out and 'private-body' not in out and 'article-secret' not in out
        )
        assert EN not in alice.cmd('ACCOUNT')


def save_japanese_in_raw(binary, data, members):
    with station_client(Server(binary, data, members=members), Client) as alice:
        auth(alice, 'alice')
        command(alice, 'PING', b'PONG')  # raw response stays unchanged
        alice.send(b'LANG ja\n')
        assert b'ja' in alice.line()
        command(alice, 'PREFS SAVE', b'PREFS SAVED')


def check_telnet_owner_notice(binary, data, members):
    with station_client(
        Server(binary, data, members=members, menu=True, telnet=True, language='en'), Telnet
    ) as session:
        out = retry_telnet_login(session, 'alice', PASSWORD, hidden_notices=(JA, EN))
        assert out.count(JA.encode()) == 1 and EN.encode() not in out
        check_other_member_notices(session, 'bob', PASSWORD, (JA, EN))


def consume_draft(binary, data, members, action):
    with station_client(Server(binary, data, members=members), Client) as alice:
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


def check_no_reminder(binary, data, members):
    with station_client(Server(binary, data, members=members, menu=True), Menu) as alice:
        alice.until()
        alice.cmd('LOGIN alice', '> ')
        out = alice.cmd(PASSWORD)
        assert JA not in out and EN not in out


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
