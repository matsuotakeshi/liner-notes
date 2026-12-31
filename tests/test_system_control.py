"""Administrator controls act on guest/transfer sessions and stop child engines."""

import pathlib
import sys
import tempfile
import subprocess
import socket
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet, disconnected

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector


def prepare_vault(directory, ctl, vault):
    helper = directory / 'helper'
    helper.write_text('#!/bin/sh\nexec sleep 30\n')
    helper.chmod(0o700)
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    return helper


def register_members(binary, data, users, admins):
    server = Server(binary, data, members=users)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        server.close()
    admins.write_text('1\n')


def connection_rows(api):
    api.protocol.request('CONNECTIONS', lambda x: x == b'CONNECTIONS')
    rows = []
    while True:
        row = api.protocol.line()
        if row == b'END CONNECTIONS':
            return rows
        if row.startswith(b'CONNECTION '):
            rows.append(row.split())


def start_upload(terminal):
    terminal.cmd('LOGIN bob', b'> ')
    terminal.cmd(PASSWORD)
    terminal.cmd('ZUPLOAD', b'1 GiB.\r\n')


def check_transfer_disconnect(api, terminal):
    rows = connection_rows(api)
    target = next(int(x[1]) for x in rows if x[2:4] == [b'bob', b'ZMODEM'])
    api.protocol.request('ANNOUNCE no-transfer-injection', lambda x: x == b'ANNOUNCE SENT')
    terminal.sock.settimeout(0.2)
    try:
        data = terminal.sock.recv(4096)
        assert b'no-transfer-injection' not in data
    except socket.timeout:
        pass
    api.protocol.request(
        f'DISCONNECT {target} CONFIRM', lambda x: x == f'DISCONNECTED {target}'.encode()
    )
    disconnected(terminal)


def check_guest_disconnect(api, guest):
    guest_target = next(int(x[1]) for x in connection_rows(api) if x[2] == b'guest')
    api.protocol.request(
        f'DISCONNECT {guest_target} CONFIRM',
        lambda x: x == f'DISCONNECTED {guest_target}'.encode(),
    )
    disconnected(guest)


def check_shutdown(api, server, terminal):
    api.protocol.request('SHUTDOWN 1 end-test', lambda x: x == b'SHUTDOWN SCHEDULED 1')
    server.proc.wait(timeout=8)
    assert server.proc.returncode == 0
    disconnected(terminal)


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='system-control-') as name:
        directory = pathlib.Path(name)
        data = directory / 'data'
        users = directory / 'users'
        admins = directory / 'admins'
        vault = directory / 'vault'
        helper = prepare_vault(directory, ctl, vault)
        register_members(binary, data, users, admins)
        server = Server(
            binary,
            data,
            members=users,
            admins=admins,
            vault=vault,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
        )
        api = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        terminal = Telnet(server.port)
        guest = Telnet(server.port)

        try:
            terminal.until()
            guest.until()
            start_upload(terminal)
            check_transfer_disconnect(api, terminal)
            check_guest_disconnect(api, guest)
            terminal.close()
            terminal = Telnet(server.port)
            terminal.until()
            start_upload(terminal)
            check_shutdown(api, server, terminal)
        finally:
            api.close()
            terminal.close()
            guest.close()
            server.close()
    print(
        'PASS: admin disconnect of ZMODEM and guest connections; announcements never enter transfer wire; scheduled stop reaps active child'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
