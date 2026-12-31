"""Explicit external IPv4 binding without changing the default listener."""

from contextlib import closing
import pathlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_telnet import Client


def check_invalid_addresses(binary, directory):
    for address in ['', 'localhost', '::1', '256.0.0.1', '127.0.0.1:2222', '0.0.0.0 extra']:
        path = directory / 'invalid'
        result = subprocess.run(
            [binary, '--bind', address, '0', str(path)], capture_output=True, timeout=5
        )
        assert result.returncode and b'--bind' in result.stderr and not path.exists()


def check_telnet_listener(binary, directory, address, host):
    target = host if host and address != '127.0.0.1' else '127.0.0.1'
    server = Server(
        binary,
        directory / 'data',
        members=directory / 'users',
        menu=True,
        telnet=True,
        language='en',
        bind=address,
    )
    with closing(server), closing(Client(server.port, host=target)) as client:
        assert b'Liner notes' in client.until()
        assert b'PONG' in client.cmd('PING')
        client.cmd('Q', b'> ')
        assert b'Goodbye' in client.cmd('Y', b'Goodbye.')


def check_wildcard_conflict(binary, directory):
    # Wildcard listening remains exclusive; a second listener must fail.
    with closing(Server(binary, directory / 'data', bind='0.0.0.0')) as server:
        result = subprocess.run(
            [binary, '--bind', '0.0.0.0', str(server.port)], capture_output=True, timeout=5
        )
        assert result.returncode and b'listen setup failed' in result.stderr


def run(binary, host=None):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='bind-') as d:
        directory = pathlib.Path(d)
        check_invalid_addresses(binary, directory)
        addresses = ['127.0.0.1', '0.0.0.0'] + ([host] if host else [])
        for address in addresses:
            check_telnet_listener(binary, directory, address, host)
        check_wildcard_conflict(binary, directory)
        print(
            'PASS: explicit loopback/wildcard binding, Telnet menus, invalid address rejection and bind conflict'
        )
        if host:
            print('PASS: specific LAN address and wildcard reached through the LAN address')


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)
