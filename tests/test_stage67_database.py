"""Authoritative SQLite migration, restart, crash, exclusivity and rollback."""

from contextlib import ExitStack, closing, contextmanager
from pathlib import Path
import hashlib
import sqlite3
import subprocess
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows
from test_mail import send


def seed_legacy_station(binary, board, members):
    server = Server(binary, board, members=members)
    with closing(server), closing(Client(server.port)) as client:
        auth(client, 'alice', True)
        post(client, 'legacy', 'legacy article')
        send(client, 'alice', 'legacy mail', 'private legacy mail')
        assert cmd(client, 'PROFILESET MACHINE PC98') == b'PROFILE SAVED'


def check_migrated_copy(binary, tool, p):
    with tempfile.TemporaryDirectory(prefix='migrate67-') as migrated:
        destination = Path(migrated) / 'copy'
        subprocess.run(
            [
                sys.executable,
                str(tool),
                'db-migrate',
                '--root',
                str(p),
                '--board',
                'notes',
                '--members',
                'members',
                str(destination),
            ],
            check=True,
            capture_output=True,
        )
        migrated_server = Server(
            binary,
            destination / 'notes',
            members=destination / 'members',
            options=['--database', str(destination / 'liner.sqlite')],
        )
        with closing(migrated_server), closing(Client(migrated_server.port)) as client:
            auth(client, 'alice')
            assert read(client, 1)[2] == 'legacy article\r\n'


@contextmanager
def crash_with_live_client(server):
    """Stop the writer before closing its client, even on a failed assertion."""
    with ExitStack() as connections:
        try:
            client = connections.enter_context(closing(Client(server.port)))
            yield client
        finally:
            server.close(crash=True)


def check_exclusive_writer_and_crash(binary, board, members, options):
    server = Server(binary, board, members=members, options=options)
    with crash_with_live_client(server) as client:
        auth(client, 'alice')
        assert read(client, 1)[2] == 'legacy article\r\n'
        assert post(client, 'sqlite', 'SQLite authoritative article') == 2
        assert cmd(client, 'MAIL GET 1') == b'MAIL IMPORTED TO BUFFER'
        cmd(client, 'MAIL EXIT')
        cmd(client, 'PROFILESET MACHINE FreeBSD')
        assert b'MACHINE FreeBSD' in rows(client, 'PROFILE', b'END PROFILE')
        second = subprocess.run(
            [binary, *options, '0', str(board), str(members)], capture_output=True, timeout=5
        )
        assert second.returncode != 0 and b'database:' in second.stderr, second.stderr


def check_restart_without_legacy_files(binary, p, board, members, originals):
    # Remove only fixtures from the live fixture directory; backups stay present.
    old = p / 'legacy-backup'
    old.mkdir()
    for q in originals:
        q.rename(old / q.name)
    server = Server(
        binary, board, members=members, options=['--database', str(p) + '/./liner.sqlite']
    )
    with closing(server), closing(Client(server.port)) as client:
        auth(client, 'alice')
        assert read(client, 2)[2] == 'SQLite authoritative article\r\n'
        assert b'MACHINE FreeBSD' in rows(client, 'PROFILE', b'END PROFILE')
        assert post(client, 'after crash', 'third article') == 3
        assert cmd(client, 'WITHDRAW 2 CONFIRM') == b'WITHDRAW SAVED 2'
    assert not board.exists() and not members.exists(), (
        'SQLite operation recreated legacy primary files'
    )


def check_compacted_backup(binary, tool, p, database):
    with tempfile.TemporaryDirectory(prefix='db67-maint-') as work:
        work = Path(work)
        archive = work / 'backup.tar.gz'
        restored = work / 'compact'
        subprocess.run(
            [
                sys.executable,
                str(tool),
                'db-backup',
                '--root',
                str(p),
                '--database',
                str(database),
                '--board',
                'notes',
                '--members',
                'members',
                str(archive),
            ],
            check=True,
            capture_output=True,
        )
        subprocess.run(
            [sys.executable, str(tool), 'verify', str(archive)], check=True, capture_output=True
        )
        result = subprocess.run(
            [
                sys.executable,
                str(tool),
                'db-compact',
                str(archive),
                str(restored),
                '--reclaim-withdrawn',
                '--all-stores',
            ],
            capture_output=True,
        )
        assert result.returncode == 0, (result.stdout, result.stderr)
        assert b'SQLite authoritative article' not in (restored / 'notes').read_bytes()
        server = Server(
            binary,
            restored / 'notes',
            members=restored / 'members',
            options=['--database', str(restored / 'liner.sqlite')],
        )
        with closing(server), closing(Client(server.port)) as client:
            auth(client, 'alice')
            assert read(client, 3)[2] == 'third article\r\n'
            assert post(client, 'after compact', 'fourth') == 4
            assert cmd(client, 'READ 2').startswith(b'WITHDRAWN 2')


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='database67-') as tmp:
        p = Path(tmp)
        board = p / 'notes'
        members = p / 'members'
        database = p / 'liner.sqlite'
        seed_legacy_station(binary, board, members)

        # The supported migration command creates a new copy and preserves the source.
        tool = Path(__file__).resolve().parents[1] / 'scripts/maintenance.py'
        check_migrated_copy(binary, tool, p)

        originals = {
            q: hashlib.sha256(q.read_bytes()).hexdigest()
            for q in p.iterdir()
            if q.is_file() and not q.name.endswith('.sqlite')
        }
        options = ['--database', str(database)]
        check_exclusive_writer_and_crash(binary, board, members, options)
        assert all(
            hashlib.sha256(q.read_bytes()).hexdigest() == value for q, value in originals.items()
        )
        with closing(sqlite3.connect(database)) as db, db:
            assert db.execute('pragma integrity_check').fetchone() == ('ok',)
            names = {x[0] for x in db.execute('select name from streams')}
            assert {'notes', 'members', 'members.mail', 'members.profile'} <= names, names

        check_restart_without_legacy_files(binary, p, board, members, originals)
        check_compacted_backup(binary, tool, p, database)

        with closing(sqlite3.connect(database)) as db, db:
            ident = db.execute("select id from streams where name='notes'").fetchone()[0]
            db.execute('delete from blocks where stream=? and number=0', (ident,))
        rejected = subprocess.run(
            [binary, *options, '0', str(board), str(members)], capture_output=True, timeout=10
        )
        assert rejected.returncode != 0, 'Missing committed storage block accepted'
    print(
        'PASS stage67 authoritative DB: migration preserves originals, crash persistence, exclusive instance, no legacy dependency, missing block rejection'
    )


if __name__ == '__main__':
    run(sys.argv[1])
