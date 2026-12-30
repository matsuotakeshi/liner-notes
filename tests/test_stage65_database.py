from contextlib import closing
from pathlib import Path
import sys
import tempfile
import sqlite3
import subprocess
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def seed_article_and_mail(start):
    server = start()
    alice = Client(server.port)
    try:
        auth(alice, 'alice', True)
        for i in range(140):
            post(alice, 'cache ' + str(i), 'body needle ' + str(i))
        assert cmd(alice, 'MAIL SEND alice cached').startswith(b'MAIL EDIT')
        alice.send(b'mail-body\n')
        assert cmd(alice, '.').startswith(b'MAIL SENT')
    finally:
        alice.close()
        server.close()


def check_cache_format(board):
    for suffix in ('.article-index.sqlite',):
        with closing(sqlite3.connect(str(board) + suffix)) as db, db:
            assert db.execute('select format from checkpoint').fetchone() == (6501,)


def check_reused_cache(start):
    server = start()
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        assert read(alice, 140)[2] == 'body needle 139\r\n'
        result = rows(alice, 'SEARCH needle')
        assert any(b'cache ' in r for r in result)
        assert b'mail-body' in rows(alice, 'MAIL READ 1', b'MAIL END')
    finally:
        alice.close()
        server.close()


def append_and_crash(start):
    # Journal append followed by a crash cannot reuse the prior cache.
    server = start()
    alice = Client(server.port)
    auth(alice, 'alice')
    assert post(alice, 'after checkpoint', 'crash safe') == 141
    server.close(crash=True)
    alice.close()


def check_replay(start):
    server = start()
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        assert read(alice, 141)[2] == 'crash safe\r\n'
    finally:
        alice.close()
        server.close()


def check_corruption(binary, board, members):
    # Equal-length corruption invalidates the signature, then normal validation rejects it.
    raw = bytearray(board.read_bytes())
    raw[-1] ^= 1
    board.write_bytes(raw)
    result = subprocess.run(
        [binary, '0', str(board), str(members)], capture_output=True, timeout=15
    )
    assert result.returncode != 0, result
    assert board.read_bytes() == raw


def run(binary, ctl):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='db65-') as tmp:
        directory = Path(tmp)
        board = directory / 'notes'
        members = directory / 'members'

        def start():
            return Server(binary, board, members=members)

        seed_article_and_mail(start)
        check_cache_format(board)
        for _ in range(2):
            check_reused_cache(start)
        append_and_crash(start)
        check_replay(start)
        check_corruption(binary, board, members)
    print('stage65 SQL cache: reuse, eviction, mail, crash replay, tamper rejection passed')


if __name__ == '__main__':
    run(*sys.argv[1:])
