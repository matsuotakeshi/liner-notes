from pathlib import Path
import sys
import tempfile
import os
import time
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def write_door_fixture(station):
    game = station / 'game'
    game.write_text(
        '#!/bin/sh\necho $$ > game.pid\nprintf "GAME_USER=%s:%s\\n" "$LINER_USER_ID" "$LINER_USER"\nIFS= read -r reply\nprintf "ANSWER=%s\\n" "$reply"\n'
    )
    game.chmod(0o700)
    conf = station / 'doors'
    conf.write_text(
        f'1|0|10|{game}|{station}|Test game\n2|5|10|{game}|{station}|Restricted\n3|0|1|{game}|{station}|Timed game\n'
    )
    return conf


def check_door_access(guest, alice, station):
    assert cmd(guest, 'DOOR 1') == b'ERR login required'
    assert cmd(guest, 'GAMES') == b'ERR login required'
    auth(alice, 'alice', True)
    listing = rows(alice, 'GAMES', b'END GAMES')
    assert any(b'GAME 1 ' in x for x in listing) and not any(b'GAME 2 ' in x for x in listing), (
        listing
    )
    assert listing == [
        b'GAMES',
        b'GAME 1 10 Test game',
        b'GAME 3 1 Timed game',
        b'END GAMES',
    ], listing
    assert str(station).encode() not in b' '.join(listing)
    assert cmd(alice, 'DOOR 999') == b'ERR game unavailable'
    assert cmd(alice, 'DOOR 2') == b'ERR game unavailable'


def start_test_game(client):
    assert cmd(client, 'DOOR 1').startswith(b'Game started')
    assert client.line() == b'GAME_USER=1:alice'


def check_game_exchange(alice):
    start_test_game(alice)
    alice.send(b'hello\n')
    seen = []
    while True:
        row = alice.line()
        seen.append(row)
        if b'Back to BBS' in row:
            break
    assert b'ANSWER=hello' in seen, seen
    assert cmd(alice, 'PING') == b'PONG'


def wait_for_return(client):
    while b'Back to BBS' not in client.line():
        pass


def check_escape_and_timeout(alice):
    start_test_game(alice)
    alice.send(b'\x1d')
    wait_for_return(alice)
    assert cmd(alice, 'DOOR 3').startswith(b'Game started')
    assert alice.line() == b'GAME_USER=1:alice'
    wait_for_return(alice)
    assert cmd(alice, 'PING') == b'PONG'


def check_disconnect_cleanup(alice, guest, station):
    start_test_game(alice)
    pid = int((station / 'game.pid').read_text())
    alice.close()
    time.sleep(0.3)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        pass
    else:
        raise AssertionError('Door process survived disconnect')
    # Closing during a game must not prevent unrelated clients or server shutdown.
    assert cmd(guest, 'PING') == b'PONG'


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='doors65-') as tmp:
        station = Path(tmp)
        conf = write_door_fixture(station)
        server = Server(
            binary,
            station / 'notes',
            members=station / 'members',
            options=['--doors', str(conf)],
            language='en',
        )
        alice = Client(server.port)
        guest = Client(server.port)
        try:
            check_door_access(guest, alice, station)
            check_game_exchange(alice)
            check_escape_and_timeout(alice)
            check_disconnect_cleanup(alice, guest, station)
        finally:
            alice.close()
            guest.close()
            server.close()
    print('stage65 native PTY door: auth, level, environment, return, escape passed')


if __name__ == '__main__':
    run(sys.argv[1])
