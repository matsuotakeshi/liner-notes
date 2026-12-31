"""Outside-room delivery without public chat participation or unsafe input."""

import pathlib
import sys
import tempfile
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_chat import join, until
from test_talk import command
from test_telnet import Client as Telnet


def register_members(alice, bob, carol):
    for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
        auth(client, name, True)
    bob_id = bob.greeting.split()[1].decode()
    alice_id = alice.greeting.split()[1].decode()
    return bob_id, alice_id


def check_online(alice):
    alice.send(b'ONLINE\n')
    rows = []
    while True:
        line = alice.line()
        if line == b'CHAT END':
            break
        rows.append(line)
    assert len(rows) == 3


def check_reply(alice, bob, bob_id, alice_id):
    command(alice, 'TALK ' + bob_id, b'CHAT TALK OPEN ')
    command(alice, 'outside-secret', b'CHAT PRIVATE TO ')
    until(bob, b'CHAT PRIVATE FROM ')
    command(bob, '/REPLY', b'CHAT TALK OPEN ' + alice_id.encode())
    command(bob, 'outside-reply', b'CHAT PRIVATE TO ')
    until(alice, b'CHAT PRIVATE FROM ')
    command(bob, '//', b'TALK CLOSED')
    command(bob, 'PING', b'PONG')


def cancel_and_reopen(alice, bob, bob_id):
    command(bob, '/CANCEL', b'CANCELLED')
    command(alice, 'T ' + bob_id, b'CHAT TALK OPEN ')


def check_busy_recipient(alice, bob, carol, bob_id):
    join(carol)
    command(carol, 'public-not-for-outsiders', b'CHAT SAY ')
    time.sleep(0.55)
    command(bob, 'POST draft', b'EDIT ')
    command(alice, 'blocked-editor', b'CHAT ERROR target')
    cancel_and_reopen(alice, bob, bob_id)
    time.sleep(1.05)
    command(bob, 'PASSWD', b'CURRENT PASSWORD')
    command(alice, 'blocked-password', b'CHAT ERROR target')
    cancel_and_reopen(alice, bob, bob_id)


def check_logout(alice, bob):
    time.sleep(0.55)
    command(alice, 'after-busy', b'CHAT PRIVATE TO ')
    until(bob, b'CHAT PRIVATE FROM ')
    command(bob, 'LOGOUT', b'LOGGED OUT')
    until(alice, b'CHAT TALK GONE')
    command(alice, 'no-fallback', b'CHAT ERROR target')
    command(alice, '//', b'TALK CLOSED')
    command(alice, 'PING', b'PONG')


def check_outside_room(binary, directory):
    server = Server(binary, directory / 'bbs', members=directory / 'members')
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        bob_id, alice_id = register_members(alice, bob, carol)
        check_online(alice)
        check_reply(alice, bob, bob_id, alice_id)
        check_busy_recipient(alice, bob, carol, bob_id)
        check_logout(alice, bob)
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def login_terminals(alice, bob):
    connection_ids = []
    for client, name in [(alice, 'alice'), (bob, 'bob')]:
        initial = client.until()
        connection_ids.append(initial.split(b'RTBBS-PROBE ')[1].split()[0])
        client.cmd('LOGIN ' + name, b'> ')
        client.cmd(PASSWORD)
        client.cmd('LANG en')
    return connection_ids


def check_telnet_redraw(binary, directory):
    server = Server(
        binary,
        directory / 'bbs',
        members=directory / 'members',
        menu=True,
        telnet=True,
        language='en',
    )
    alice, bob = Telnet(server.port), Telnet(server.port)
    try:
        connection_ids = login_terminals(alice, bob)
        alice.cmd('TALK ' + connection_ids[1].decode(), b'Talk #' + connection_ids[1] + b'> ')
        bob.send(b'PING')
        bob.until(b'PING')
        alice.cmd('notice', b'Talk #' + connection_ids[1] + b'> ')
        assert b'Private from' in bob.until(b'PING')
        bob.send(b'\r\n')
        response = bob.until()
        assert b'PONG' in response, response
        alice.cmd('//')
        alice.cmd('PING')
    finally:
        alice.close()
        bob.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='outside-talk-') as d:
        directory = pathlib.Path(d)
        check_outside_room(binary, directory)
        check_telnet_redraw(binary, directory)
    print(
        'PASS: outside-room talk, online roster, reply/return, no public room leak, busy editor/password rejection, logout stale-target blocking and Telnet draft redraw'
    )


if __name__ == '__main__':
    run(sys.argv[1])
