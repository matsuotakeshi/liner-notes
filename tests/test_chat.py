"""Shared-room real sockets, legacy controls, auth revocation and Telnet editing."""

from contextlib import closing
import pathlib
import sys
import tempfile
import time
from connection_fixture import connected_clients
from chat_fixture import join, register_members, until
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import BinaryConnector, RemoteError


def enter_room(alice, bob, observer, admin):
    observer.send(b'CHAT\n')
    observer.expect(b'ERR login required')
    auth(alice, 'alice')
    auth(bob, 'bob')
    auth(observer, 'carol')
    auth(admin, 'alice')
    alice.send('HANDLE アリス\n'.encode())
    alice.expect(b'PROFILE SAVED')
    assert 'アリス'.encode() in join(alice)
    join(bob)
    until(alice, b'CHAT JOIN ' + bob.greeting.split()[1] + b' ')


def check_broadcast_and_throttle(server, alice, bob):
    with closing(BinaryConnector('127.0.0.1', server.port, 'carol', PASSWORD)) as transfer:
        alice.send('こんにちは\n'.encode())
        assert until(alice, b'CHAT SAY ').endswith('こんにちは'.encode())
        assert until(bob, b'CHAT SAY ').endswith('こんにちは'.encode())
        try:
            transfer.info(1)
        except RemoteError as error:
            assert str(error) == 'ERR vault disabled'
        else:
            raise AssertionError('unexpected file')
    alice.send(b'too fast\n')
    alice.expect(b'CHAT ERROR rate')


def check_who(alice, bob, observer, admin):
    bob.send(b'W\n')
    rows = []
    while True:
        line = bob.line()
        if line == b'CHAT END':
            break
        rows.append(line)
    assert len(rows) == 4 and all(x.startswith(b'CHAT WHO ') for x in rows)
    assert {x.split()[2] for x in rows} == {
        x.greeting.split()[1] for x in (alice, bob, observer, admin)
    }


def check_board_isolation(data, alice, bob, observer):
    assert post(observer, 'BBS during chat', 'still available') == 1
    # Ordinary BBS commands become text, never storage operations.
    before = data.stat().st_size
    bob.send(b'POST not-an-article\n')
    assert until(bob, b'CHAT SAY ').endswith(b'POST not-an-article')
    until(alice, b'CHAT SAY ')
    assert data.stat().st_size == before
    observer.send(b'PING\n')
    observer.expect(b'PONG')


def check_input_and_exit(alice, bob):
    bob.send(b'/NOPE\n')
    bob.expect(b'CHAT ERROR command')
    bob.send(b'\x1b[2J\n')
    bob.expect(b'CHAT ERROR text')
    bob.send(b'\xc0\xaf\n')
    bob.expect(b'CHAT ERROR text')
    bob.send(b'x' * 513 + b'\n')
    bob.expect(b'CHAT ERROR text')
    time.sleep(0.55)
    bob.send(b'/SAY //\n')
    assert until(bob, b'CHAT SAY ').endswith(b'//')
    until(alice, b'CHAT SAY ')
    bob.send(b'//\n')
    bob.expect(b'CHAT CLOSED')
    until(alice, b'CHAT LEAVE ')
    bob.send(b'PING\n')
    bob.expect(b'PONG')


def check_history_and_revocation(alice, bob, admin):
    # New entrants see recent messages; normal BBS sessions never do.
    bob.send(b'CHAT\n')
    bob.expect(b'CHAT OPEN')
    assert until(bob, b'CHAT SAY ').endswith('こんにちは'.encode())
    until(bob, b'CHAT JOIN ' + bob.greeting.split()[1] + b' ')
    until(alice, b'CHAT JOIN ')
    admin.send(b'SUSPEND 2\n')
    admin.expect(b'SUSPENDED 2')
    until(alice, b'CHAT LEAVE ')
    until(bob, b'ERR session revoked')
    bob.close()
    admin.send(b'RESUME 2\n')
    admin.expect(b'RESUMED 2')
    alice.send(b'//\n')
    alice.expect(b'CHAT CLOSED')


def check_empty_room_history(alice, bob):
    auth(bob, 'bob')
    bob.send(b'CHAT\n')
    bob.expect(b'CHAT OPEN')
    until(
        bob, b'CHAT JOIN ' + bob.greeting.split()[1] + b' '
    )  # Public history now survives empty rooms.
    bob.close()
    time.sleep(0.15)
    join(alice)


def check_replacement(server, alice):
    # Slot reuse cannot retain the previous member's room membership.
    with closing(Client(server.port)) as replacement:
        replacement.send(b'PING\n')
        replacement.expect(b'PONG')
    alice.send(b'/QUIT\n')
    alice.expect(b'CHAT CLOSED')


def check_raw_chat(binary, data, members, admins):
    with (
        closing(Server(binary, data, members=members, admins=admins)) as server,
        connected_clients(Client, server.port, 4) as clients,
    ):
        alice, bob, observer, admin = clients
        enter_room(alice, bob, observer, admin)
        check_broadcast_and_throttle(server, alice, bob)
        check_who(alice, bob, observer, admin)
        check_board_isolation(data, alice, bob, observer)
        check_input_and_exit(alice, bob)
        check_history_and_revocation(alice, bob, admin)
        # Revocation closed Bob's original connection. Keep the new session
        # in the same shutdown slot if the empty-room check fails.
        bob = Client(server.port)
        clients[1] = bob
        check_empty_room_history(alice, bob)
        check_replacement(server, alice)


def login_and_join(alice, bob):
    # Complete both option exchanges before either session starts chat.
    # Never treat an unrelated menu prompt as a request for the secret.
    for client in (alice, bob):
        assert b'CHAT' in client.until()
    for client, name in ((alice, 'alice'), (bob, 'bob')):
        client.cmd('LOGIN ' + name, b'Password (8-128 bytes)> ')
        try:
            result = client.cmd(PASSWORD)
        except TimeoutError:
            raise AssertionError(
                f'Telnet login timeout for {name}, '
                f'received={len(client.buf)} bytes, state={client.state}'
            ) from None
        assert b'[' + name.encode() + b' | ' in result
        assert PASSWORD.encode() not in client.wire
        client.cmd('LANG en')
        assert b'CHAT enters' in client.cmd('HELP CHAT')
        client.cmd('CHAT', b'Chat> ')


def check_utf8_redraw(alice, bob):
    alice.until(b'Chat> ')
    bob.send('日本'.encode())
    bob.until('日本'.encode())
    alice.cmd('hello', b'Chat> ')
    received = bob.until('Chat> 日本'.encode())
    assert b'hello' in received
    bob.send(b'\x7f' + '語\r\n'.encode())
    assert '日語'.encode() in bob.until(b'Chat> ')
    assert '日語'.encode() in alice.until(b'Chat> ')


def check_telnet_chat(binary, data, members, admins):
    server = Server(
        binary, data, members=members, admins=admins, menu=True, telnet=True, language='en'
    )
    with closing(server), connected_clients(Telnet, server.port, 2) as (alice, bob):
        login_and_join(alice, bob)
        check_utf8_redraw(alice, bob)
        bob.cmd('/LANG ja', 'チャット> '.encode())
        assert 'チャット室'.encode() in bob.cmd('?', 'チャット> '.encode())
        bob.cmd('//')
        alice.until(b'Chat> ')
        alice.cmd('//')


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='chat-') as directory:
        root = pathlib.Path(directory)
        data = root / 'bbs'
        members = root / 'members'
        admins = root / 'admins'
        register_members(binary, data, members, admins)
        check_raw_chat(binary, data, members, admins)
        check_telnet_chat(binary, data, members, admins)
    print(
        'PASS: chat raw/Telnet broadcasts, WHO/help/leave, history privacy, no BBS side effects, guest/suspended rejection, disconnect cleanup and UTF-8 input redraw'
    )


if __name__ == '__main__':
    run(sys.argv[1])
