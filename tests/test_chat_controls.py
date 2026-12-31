"""Reception controls, identity stability, explicit recovery and isolation."""

import pathlib
import sys
import tempfile
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_chat import join, until
from test_talk import command, roster
from test_telnet import Client as Telnet


def settings(c, text):
    c.send(text.encode() + b'\n')
    rows = []
    while True:
        row = c.line()
        if row == b'CHAT END':
            return b'\n'.join(rows)
        rows.append(row)


def register_and_join(server, clients):
    for name in ('alice', 'bob', 'carol'):
        client = Client(server.port)
        clients.append(client)
        auth(client, name, True)
        join(client)


def check_reception(alice, bob, carol, bob_id):
    assert b'CHAT RECEIVE OFF' in settings(bob, '/TALK OFF')
    command(alice, '/TALK ' + bob_id, b'CHAT TALK OPEN ')
    command(alice, 'blocked-secret', b'CHAT ERROR refused')
    roster(bob, b'blocked-secret')
    roster(carol, b'blocked-secret')
    assert b'CHAT RECEIVE ON' in settings(bob, '/TALK ON')
    command(alice, 'accepted-secret', b'CHAT PRIVATE TO ')
    until(bob, b'CHAT PRIVATE FROM ')


def check_muted_messages(alice, bob, carol):
    assert b'CHAT MUTED alice' in settings(bob, '/MUTE alice')
    time.sleep(0.55)
    command(alice, 'muted-secret', b'CHAT ERROR refused')
    roster(bob, b'muted-secret')
    roster(carol, b'muted-secret')
    command(alice, '//', b'CHAT TALK CLOSED')
    command(alice, 'muted-public', b'CHAT SAY ')
    assert until(carol, b'CHAT SAY ').endswith(b'muted-public')
    roster(bob, b'muted-public')


def check_same_account(server, clients, bob, bob_id):
    # Same account on another connection cannot bypass the mute.
    other = Client(server.port)
    clients.append(other)
    auth(other, 'alice')
    join(other)
    command(other, '/TALK ' + bob_id, b'CHAT TALK OPEN ')
    command(other, 'other-secret', b'CHAT ERROR refused')
    roster(bob, b'other-secret')
    command(other, '/LEAVE', b'CHAT CLOSED')
    other.close()
    clients.remove(other)


def check_offline_unmute(alice, bob, carol):
    command(alice, '/LEAVE', b'CHAT CLOSED')
    assert b'CHAT MUTED alice' in settings(bob, '/MUTES')
    # Offline removal works, and unrelated users stay visible.
    assert b'CHAT MUTED alice' not in settings(bob, '/UNMUTE alice')
    command(carol, 'visible-public', b'CHAT SAY ')
    assert until(bob, b'CHAT SAY ').endswith(b'visible-public')
    command(bob, '/MUTE missing', b'CHAT ERROR mute')
    command(bob, '/MUTE bob', b'CHAT ERROR mute')


def check_return_to_chat(alice, bob, carol, bob_id):
    join(alice)
    roster(bob)
    roster(carol)
    settings(bob, '/MUTE alice')
    settings(bob, '/TALK OFF')
    command(bob, '/LEAVE', b'CHAT CLOSED')
    join(bob)
    status = settings(bob, '/MUTES')
    assert b'CHAT RECEIVE OFF' in status and b'CHAT MUTED alice' in status
    settings(bob, '/TALK ON')
    settings(bob, '/UNMUTE alice')
    command(alice, '/TALK ' + bob_id, b'CHAT TALK OPEN ')
    time.sleep(0.55)
    command(alice, 'reset-secret', b'CHAT PRIVATE TO ')
    until(bob, b'CHAT PRIVATE FROM ')
    roster(carol, b'reset-secret')


def check_reception_controls(binary, directory):
    server = Server(binary, directory / 'bbs', members=directory / 'members')
    clients = []
    try:
        register_and_join(server, clients)
        alice, bob, carol = clients
        _alice_id, bob_id = [
            participant.greeting.split()[1].decode() for participant in (alice, bob)
        ]
        for participant in clients:
            roster(participant)
        check_reception(alice, bob, carol, bob_id)
        check_muted_messages(alice, bob, carol)
        check_same_account(server, clients, bob, bob_id)
        check_offline_unmute(alice, bob, carol)
        check_return_to_chat(alice, bob, carol, bob_id)
    finally:
        for client in clients:
            client.close()
        server.close()


def check_bilingual_menu(binary, directory):
    server = Server(
        binary,
        directory / 'bbs',
        members=directory / 'members',
        menu=True,
        telnet=True,
        language='en',
    )
    terminal = Telnet(server.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN alice', b'> ')
        terminal.cmd(PASSWORD)
        assert b'/MUTE' in terminal.cmd('HELP TALK')
        terminal.cmd('CHAT', b'Chat> ')
        assert b'Private reception: OFF' in terminal.cmd('/TALK OFF', b'Chat> ')
        terminal.cmd('/LANG ja', 'チャット> '.encode())
        assert '個別トーク受信: ON'.encode() in terminal.cmd('/TALK ON', 'チャット> '.encode())
        assert 'ログイン名'.encode() in terminal.cmd('/MUTE missing', 'チャット> '.encode())
        terminal.cmd('/LEAVE')
    finally:
        terminal.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='chat-controls-') as d:
        directory = pathlib.Path(d)
        check_reception_controls(binary, directory)
        check_bilingual_menu(binary, directory)
    print(
        'PASS: reception off/on, per-login private/public mute, same-account reconnection protection, unrelated delivery, offline unmute, visit persistence, bilingual controls and HELP TALK'
    )


if __name__ == '__main__':
    run(sys.argv[1])
