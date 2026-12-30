"""Transfer a logical SQLite backup through two native runtime architectures."""

import argparse
from contextlib import closing
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from test_board import Server, post, read
from test_mail import send, read as read_mail
from test_members import auth
from test_runtime import Client

ADMIN = Path(__file__).resolve().parents[1] / 'scripts/maintenance.py'


def admin(*args):
    subprocess.run([sys.executable, ADMIN, *args], check=True)


def verify_db(database):
    with closing(sqlite3.connect(database)) as db:
        assert db.execute('PRAGMA integrity_check').fetchall() == [('ok',)]
        assert db.execute('PRAGMA foreign_key_check').fetchall() == []


def check_runtime_architecture(runtime, phase):
    expected_width = 4 if phase == 'update' else 8
    assert struct.calcsize('P') == expected_width
    with runtime.open('rb') as stream:
        assert stream.read(5) == b'\x7fELF' + bytes([1 if expected_width == 4 else 2])
    return expected_width


def exercise_messages(client, phase):
    if phase == 'seed':
        assert post(client, '基準記事', 'Created on 64-bit') == 1
        assert send(client, 'test-abi', 'Seed mail', 'Mail from 64-bit') == 1
    else:
        assert read(client, 1) == (0, '基準記事', 'Created on 64-bit\r\n')
        assert b'Mail from 64-bit' in read_mail(client, 1)
        client.send(b'0\n')
        client.expect(b'MAIL CLOSED')
        if phase == 'update':
            assert post(client, '32-bit reply', 'Reply from 32-bit', 1) == 2
            assert send(client, 'test-abi', 'Reply mail', 'Mail from 32-bit') == 2
        else:
            assert read(client, 2) == (1, '32-bit reply', 'Reply from 32-bit\r\n')
            assert b'Mail from 32-bit' in read_mail(client, 2)


def check_membership_and_messages(runtime, root, db, phase):
    options = ['--database-structured', str(db)]
    with closing(
        Server(str(runtime), root / 'notes', members=root / 'members', options=options)
    ) as server:
        with closing(Client(server.port)) as client:
            auth(client, 'test-abi', phase == 'seed')
            exercise_messages(client, phase)


def backup_store(root, db, result):
    admin(
        'db-backup',
        '--root',
        root,
        '--database',
        db,
        '--board',
        'notes',
        '--members',
        'members',
        result,
    )


def exercise(runtime, phase, input_archive, result):
    expected_width = check_runtime_architecture(runtime, phase)
    with tempfile.TemporaryDirectory(prefix='liner-x86-db-') as scratch:
        root = Path(scratch) / 'store'
        if phase == 'seed':
            root.mkdir()
        else:
            admin('db-restore', input_archive, root)
        db = root / 'liner.sqlite'
        if phase != 'seed':
            verify_db(db)
        check_membership_and_messages(runtime, root, db, phase)
        verify_db(db)
        if result:
            backup_store(root, db, result)
    print(f'PASS: Liner Notes SQLite {phase} on {8 * expected_width}-bit')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('phase', choices=('seed', 'update', 'verify'))
    parser.add_argument('runtime', type=lambda p: Path(p).resolve(strict=True))
    parser.add_argument('--input', type=lambda p: Path(p).resolve(strict=True))
    parser.add_argument('--output', type=lambda p: Path(p).resolve())
    args = parser.parse_args()
    if (args.input is None) != (args.phase == 'seed') or (args.output is None) != (
        args.phase == 'verify'
    ):
        parser.error('seed needs --output, update needs --input and --output, verify needs --input')
    exercise(args.runtime, args.phase, args.input, args.output)
