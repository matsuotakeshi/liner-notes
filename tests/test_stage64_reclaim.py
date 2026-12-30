"""Offline reclaim removes article and FTS copies, preserving backups and state."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile
import subprocess
import hashlib
import sqlite3
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd

ROOT = Path(__file__).resolve().parents[1]


def file_digests(source):
    return {
            f.name: hashlib.sha256(f.read_bytes()).hexdigest()
            for f in source.iterdir()
            if f.is_file()
        }


def seed_withdrawn_article(binary, board, members):
    server = Server(binary, board, members=members)
    alice = Client(server.port)
    try:
        auth(alice, 'alice', True)
        assert post(alice, 'withdrawn', 'body-must-be-physically-removed') == 1
        assert post(alice, 'hidden', 'hidden-body-retained') == 2
        assert cmd(alice, 'WITHDRAW 1 CONFIRM') == b'WITHDRAW SAVED 1'
    finally:
        alice.close()
        server.close()


def hide_and_checkpoint(binary, board, members, admins):
    admins.write_text('1\n')
    server = Server(binary, board, members=members, admins=admins)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        assert cmd(alice, 'HIDE 2') == b'HIDDEN SAVED 2'
    finally:
        alice.close()
        server.close()
    with closing(sqlite3.connect(str(board) + '.features.sqlite')) as db, db:
        db.execute('insert into news values(1,0,123)')


def backup_and_compact(directory, source):
    def tool(*args):
        result = subprocess.run(
            [sys.executable, str(ROOT / 'scripts/maintenance.py')] + list(map(str, args)),
            capture_output=True,
            timeout=60,
        )
        assert result.returncode == 0, result.stderr

    archive = directory / 'backup.tar.gz'
    restored = directory / 'restored'
    tool('backup', '--root', source, '--board', 'notes', '--members', 'members', archive)
    archive_digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    tool('compact', archive, restored, '--reclaim-withdrawn')
    return archive, restored, archive_digest


def check_reclaimed_bodies(restored):
    assert not list(restored.glob('*-index.sqlite*'))
    assert b'body-must-be-physically-removed' not in (restored / 'notes').read_bytes()
    assert b'hidden-body-retained' in (restored / 'notes').read_bytes()


def check_checkpoint(restored):
    with closing(sqlite3.connect(restored / 'notes.features.sqlite')) as db, db:
        assert db.execute('select stamp from news').fetchone() == (123,)


def check_restored_board(binary, restored):
    server = Server(
        binary, restored / 'notes', members=restored / 'members', admins=restored / 'admins'
    )
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        response = cmd(alice, 'READ 1')
        assert response.startswith(b'WITHDRAWN 1 PARENT '), response
        assert cmd(alice, 'RESTORE 2') == b'RESTORED 2'
        assert read(alice, 2)[2] == 'hidden-body-retained\r\n'
        assert post(alice, 'next', 'new') == 3
    finally:
        alice.close()
        server.close()
    assert (
        b'body-must-be-physically-removed'
        not in (restored / 'notes.article-index.sqlite').read_bytes()
    )


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='reclaim64-') as tmp:
        directory = Path(tmp)
        source = directory / 'data'
        source.mkdir()
        board = source / 'notes'
        members = source / 'members'
        admins = source / 'admins'
        seed_withdrawn_article(binary, board, members)
        hide_and_checkpoint(binary, board, members, admins)
        before = file_digests(source)

        archive, restored, archive_digest = backup_and_compact(directory, source)
        check_reclaimed_bodies(restored)
        assert before == file_digests(source)
        assert hashlib.sha256(archive.read_bytes()).hexdigest() == archive_digest
        check_checkpoint(restored)
        check_restored_board(binary, restored)
    print(
        'PASS: management CLI backup/reclaim/restart; withdrawn body and old FTS removed, HIDE preserved, IDs and checkpoint retained, originals unchanged'
    )


if __name__ == '__main__':
    run(sys.argv[1])
