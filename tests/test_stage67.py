# Permission, shared-buffer, scoped vault and timezone regression checks.

import shlex
import os

from pathlib import Path
import sys
import tempfile
import subprocess
from test_board import Server, post
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def register_members(binary, directory):
    server = Server(
        binary, directory / 'notes', members=directory / 'members', vault=directory / 'vault'
    )
    for name in ('admin', 'sigop', 'alice', 'bob'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()


def assign_forum(server, clients, admin, sigop):
    for spec in (
        '2|1|member|member|Forum|info',
        '3|2|member|member|Child|info',
        '4|1|member|member|Other|info',
    ):
        assert cmd(admin, 'BOARDSET ' + spec).startswith(b'BOARD UPDATED')
    assert cmd(admin, 'SIGOP 2 2').startswith(b'SIGOP SET')
    sigop.close()
    sigop = Client(server.port)
    auth(sigop, 'sigop')
    clients[1] = sigop
    return sigop


def check_withdrawal(clients, admin, sigop, alice, bob):
    for client in clients:
        cmd(client, 'BOARD 3')
    ident = post(alice, 'withdraw by inherited sigop', 'private reclaim marker 67')
    assert cmd(bob, f'WITHDRAW {ident} CONFIRM') == b'ERR article owner'
    assert cmd(sigop, f'WITHDRAW {ident} CONFIRM') == f'WITHDRAW SAVED {ident}'.encode()
    log = rows(admin, f'AUDIT ARTICLE {ident}')
    assert any(b'WITHDRAW' in x or b'withdraw' in x for x in log), log
    cmd(alice, 'BOARD 4')
    other = post(alice, 'outside scope', 'remain visible')
    cmd(sigop, 'BOARD 4')
    assert cmd(sigop, f'WITHDRAW {other} CONFIRM') == b'ERR article owner'
    cmd(admin, 'BOARD 4')
    assert cmd(admin, f'WITHDRAW {other} CONFIRM') == f'WITHDRAW SAVED {other}'.encode()


def check_buffer_import(admin, alice):
    cmd(alice, 'BOARD 3')
    source = post(alice, 'copy', 'shared source')
    assert cmd(admin, 'BOARDSET 3|2|member|none|Child|info').startswith(b'BOARD UPDATED')
    assert cmd(alice, f'GET {source}') == b'ARTICLE IMPORTED TO BUFFER'
    assert cmd(alice, 'PING') == b'PONG'  # GET does not enter a posting editor.
    assert cmd(alice, 'BUFFER') == b'DOCUMENT EDIT'
    cmd(alice, '/CANCEL')


def finish_listing(alice):
    while not alice.line().startswith(b'END NEXT '):
        pass


def check_vault_scope(admin, alice):
    for path in ('-', 'games', 'games/action', 'other'):
        result = cmd(admin, f'FILEBOARDSET {path}|member|member')
        assert result.startswith(b'FILEBOARD UPDATED'), result
    assert cmd(alice, 'FILEBOARD games').startswith(b'FILEBOARDSETTING games|')
    assert cmd(alice, 'FILESEARCH games|*.zip').startswith(b'FILESEARCH games|')
    finish_listing(alice)
    assert cmd(alice, 'FILENEWS games|2000-01-01').startswith(b'FILENEWS games|')
    finish_listing(alice)


def check_calendar():
    # Calendar boundary and DST conversion, no modification of recorded UTC values.
    source = Path(__file__).resolve().parents[1] / 'src'
    with tempfile.TemporaryDirectory(prefix='date67-') as tmp:
        directory = Path(tmp)
        code = directory / 'date.c'
        exe = directory / 'date'
        code.write_text(
            '#define _POSIX_C_SOURCE 200809L\n#include "date_filter.h"\n#include <stdio.h>\nint main(int n,char **v){uint64_t t;if(n!=3)return 2;setenv("TZ",v[1],1);tzset();if(!date_filter(v[2],&t))return 1;printf("%llu\\n",(unsigned long long)t);return 0;}\n'
        )
        subprocess.run(
            [
                *shlex.split(os.environ.get('CC', 'cc')),
                *shlex.split(os.environ.get('CFLAGS', '')),
                '-std=c11',
                '-Wall',
                '-Wextra',
                '-Werror',
                '-I' + str(source),
                str(code),
                '-o',
                str(exe),
            ],
            check=True,
        )

        def stamp(zone, date):
            return int(subprocess.check_output([exe, zone, date]))

        assert stamp('UTC', '2026-10-31') - stamp('Asia/Tokyo', '2026-10-31') == 9 * 3600
        assert (
            stamp('America/New_York', '2026-03-09') - stamp('America/New_York', '2026-03-08')
            == 23 * 3600
        )
        assert subprocess.run([exe, 'UTC', '2026-02-30'], capture_output=True).returncode == 1


def run(binary, vaultctl):
    binary, vaultctl = map(lambda directory: str(Path(directory).resolve()), (binary, vaultctl))
    with tempfile.TemporaryDirectory(prefix='stage67-') as tmp:
        directory = Path(tmp)
        admins = directory / 'admins'
        admins.write_text('1\n')
        subprocess.run(
            [vaultctl, 'init', str(directory / 'vault')], check=True, capture_output=True
        )
        register_members(binary, directory)
        server = Server(
            binary,
            directory / 'notes',
            members=directory / 'members',
            vault=directory / 'vault',
            admins=admins,
        )
        clients = [Client(server.port) for _ in range(4)]
        try:
            for client, name in zip(clients, ('admin', 'sigop', 'alice', 'bob')):
                auth(client, name)
            admin, sigop, alice, bob = clients
            sigop = assign_forum(server, clients, admin, sigop)
            check_withdrawal(clients, admin, sigop, alice, bob)
            check_buffer_import(admin, alice)
            check_vault_scope(admin, alice)
        finally:
            for client in clients:
                client.close()
            server.close()
    check_calendar()
    print('PASS stage67 permission, shared buffer, file scope, timezone/DST')


if __name__ == '__main__':
    run(*sys.argv[1:])
