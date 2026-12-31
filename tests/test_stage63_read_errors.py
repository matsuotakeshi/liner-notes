"""A disk body read error must not produce a successful partial search/import."""

from pathlib import Path
import os
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_members import auth
from test_mail import send
from test_stage58 import cmd


def prepare_body(kind, alice):
    if kind == 'article':
        post(alice, 'title', 'body-token')
    elif kind == 'mail':
        send(alice, 'bob', 'title', 'body-token')
    else:
        assert cmd(alice, 'MAIL SEND bob draft').startswith(b'MAIL EDIT')
        alice.send(b'body-token\n')
        assert cmd(alice, '/SAVE') == b'MAIL DRAFT SAVED'


def truncate_body_store(base, kind):
    # Simulate an external operator/disk fault ignoring the store lock.
    path = base / ('notes' if kind == 'article' else 'members.mail')
    with path.open('r+b') as store:
        store.truncate(8)


def check_failure_and_ping(kind, alice, bob):
    result = cmd(
        bob if kind == 'mail' else alice,
        {
            'article': 'FIND ALL * body-token',
            'mail': 'MAIL SEARCH body-token',
            'draft': 'MAIL RESUME',
        }[kind],
    )
    assert result == b'ERR storage unavailable', result
    if kind != 'article':
        assert cmd(alice, 'MAIL 0') == b'MAIL CLOSED'
    assert cmd(alice, 'PING') == b'PONG'


def check_store(binary, station, kind):
    base = station / kind
    base.mkdir()
    server = Server(binary, base / 'notes', members=base / 'members')
    alice = Client(server.port)
    bob = Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        prepare_body(kind, alice)
        truncate_body_store(base, kind)
        check_failure_and_ping(kind, alice, bob)
    finally:
        alice.close()
        bob.close()
        server.close()


def run(binary):
    if os.name != 'posix':
        print('SKIP: forced external truncation requires POSIX advisory locks')
        return
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory() as tmp:
        station = Path(tmp)
        for kind in ('article', 'mail', 'draft'):
            check_store(binary, station, kind)
    print(
        'PASS lazy body faults: article/mail searches reject disk read failure; peer commands survive'
    )


if __name__ == '__main__':
    run(sys.argv[1])
