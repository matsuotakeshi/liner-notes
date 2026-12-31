"""Common setup and wire helpers for the vault integration tests."""

import subprocess

from test_board import Server
from test_members import auth
from test_notes import page
from test_runtime import Client


def vault_cli(ctl, *, timeout):
    def cli(*args, ok=True, preexec_fn=None):
        r = subprocess.run(
            [ctl, *map(str, args)],
            capture_output=True,
            text=True,
            encoding='utf-8',
            timeout=timeout,
            preexec_fn=preexec_fn,
        )
        assert (r.returncode == 0) == ok, (args, r.stdout, r.stderr)
        return r.stdout

    return cli


def register_members(binary, data, users):
    server = Server(binary, data, members=users)
    admin, reader = Client(server.port), Client(server.port)
    try:
        auth(admin, 'alice', True)
        auth(reader, 'bob', True)
    finally:
        admin.close()
        reader.close()
        server.close()


def read_audit_events(admin):
    events = []
    cursor = 0
    while True:
        _, rows, cursor = page(admin, 'FILEAUDIT' + (f' {cursor}' if cursor else ''))
        events += rows
        if not cursor:
            break
    return events
