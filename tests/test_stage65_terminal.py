"""Real Telnet PTY, revocation, and classic editor confirmation."""

from pathlib import Path
import sys
import tempfile
import os
import time
from test_board import Server, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_stage58 import cmd
from test_stage64_details import until


def prepare_door(directory):
    game = directory / 'game'
    game.write_text(
        '#!/bin/sh\necho $$ > game.pid\nprintf "First> "\nIFS= read -r a\nprintf "Second> "\nIFS= read -r b\nprintf "VALUES=%s,%s\\n" "$a" "$b"\n'
    )
    game.chmod(0o700)
    config = directory / 'doors'
    config.write_text(f'1|0|10|{game}|{directory}|Interactive test\n')
    return config


def register_accounts(binary, directory):
    server = Server(binary, directory / 'notes', members=directory / 'members', language='en')
    client = Client(server.port)
    try:
        auth(client, 'alice', True)
        client.close()
        client = Client(server.port)
        auth(client, 'admin', True)
    finally:
        client.close()
        server.close()
    admins = directory / 'admins'
    admins.write_text('2\n')
    return admins


def login_terminals(alice, admin):
    for wire, name in [(alice, 'alice'), (admin, 'admin')]:
        wire.until()
        wire.cmd('LOGIN ' + name, b'> ')
        wire.cmd(PASSWORD)


def check_guest_posting(server, admin):
    guest = Telnet(server.port)
    try:
        guest.until()
        assert b'Please log in' in guest.cmd('POST')
        admin.cmd('BOARDSET 1|0|all|all|Public|guest test')
        admin.cmd('BOARDGUEST 1 ON')
        assert b'New note title' in guest.cmd('POST', b'> ')
        guest.cmd('Guest title', b'Body > ')
        guest.cmd('/CANCEL')
    finally:
        guest.close()


def check_door_input(alice):
    assert b'Interactive test' in alice.cmd('GAMES')
    alice.cmd('DOOR 1', b'First> ')
    alice.send(b'one\r\n')
    alice.until(b'Second> ')
    alice.send(b'two\r\n')
    out = alice.until()
    assert b'VALUES=one,two' in out, out


def check_revocation(alice, admin, directory):
    alice.cmd('DOOR 1', b'First> ')
    pid = int((directory / 'game.pid').read_text())
    assert b'DOOR' in admin.cmd('CONNECTIONS')
    admin.cmd('LEVEL 1 1')
    alice.sock.settimeout(5)
    while alice.sock.recv(8192):
        pass
    time.sleep(0.5)  # bounded Door hangup grace before SIGKILL
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        pass
    else:
        raise AssertionError('Door survived account revocation')


def check_telnet(binary, directory, admins, config):
    server = Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        admins=admins,
        language='en',
        menu=True,
        telnet=True,
        options=['--doors', str(config)],
    )
    alice = Telnet(server.port)
    admin = Telnet(server.port)
    try:
        login_terminals(alice, admin)
        check_guest_posting(server, admin)
        check_door_input(alice)
        check_revocation(alice, admin, directory)
    finally:
        alice.close()
        admin.close()
        server.close()


def start_draft(client):
    cmd(client, 'EDITOR LINE')
    assert cmd(client, 'POST receive').startswith(b'EDIT')
    client.send(b'A\nkeep\n//\n')
    assert client.line() == b'DRAFT LINE INSERTED'


def receive_text(client, clear_answer, body):
    client.send(b'U\n')
    until(client, b'(N appends) > ')
    client.send(clear_answer)
    assert b'Receiving text' in client.line()
    client.send(body)
    until(client, b'Text received. Continue editing.\r\n')


def check_editor(binary, directory):
    server = Server(binary, directory / 'notes', members=directory / 'members', language='en')
    client = Client(server.port)
    try:
        auth(client, 'alice')
        start_draft(client)
        receive_text(client, b'N\n', b'append\n')
        receive_text(client, b'Y\n', b'replacement\n')
        client.send(b'0\n')
        until(client, b'> ')
        assert cmd(client, 'W').startswith(b'SAVED 1')
        assert read(client, 1)[2] == 'replacement\r\n'
    finally:
        client.close()
        server.close()


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='terminal65-') as tmp:
        directory = Path(tmp)
        config = prepare_door(directory)
        admins = register_accounts(binary, directory)
        check_telnet(binary, directory, admins, config)
        check_editor(binary, directory)
    print(
        'stage65 Telnet PTY CRLF, connections, revocation cleanup, U clear/append confirmation passed'
    )


if __name__ == '__main__':
    run(sys.argv[1])
