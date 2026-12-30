"""Re-enter a committed cascade intent before any child has been processed."""

from contextlib import closing
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='delete65-') as tmp:
        p = Path(tmp)
        admins = p / 'admins'

        def start():
            return Server(
                binary,
                p / 'notes',
                members=p / 'members',
                admins=admins if admins.exists() else None,
            )

        s = start()
        a = Client(s.port)
        try:
            auth(a, 'admin', True)
        finally:
            a.close()
            s.close()
        admins.write_text('1\n')
        s = start()
        a = Client(s.port)
        try:
            auth(a, 'admin')
            for spec in (
                '2|1|all|member|Parent|parent',
                '3|2|all|member|Child|child',
                '4|1|all|member|Spare|spare',
            ):
                assert cmd(a, 'BOARDSET ' + spec).startswith(b'BOARD UPDATED')
            cmd(a, 'BOARD 2')
            post(a, 'parent', 'body parent')
            cmd(a, 'BOARD 3')
            post(a, 'child', 'body child')
            assert cmd(a, 'BOARDDELETEALL 4 CASCADE CONFIRM') == b'BOARD TREE DELETED'
        finally:
            a.close()
            s.close()
        with closing(sqlite3.connect(p / 'notes.features.sqlite')) as db, db:
            db.executemany('INSERT INTO board_deletions VALUES(?,?,?,0)', [(2, 1, 1), (3, 1, 2)])
        before = None
        for _ in range(2):
            s = start()
            a = Client(s.port)
            try:
                auth(a, 'admin')
                assert cmd(a, 'BOARD 2') == b'ERR board unavailable'
                assert cmd(a, 'BOARD 3') == b'ERR board unavailable'
                assert post(a, 'survivor', 'root') >= 3
            finally:
                a.close()
                s.close()
            data = (p / 'notes.extras').read_bytes()
            if before is not None:
                assert data == before
            before = data
            with closing(sqlite3.connect(p / 'notes.features.sqlite')) as db, db:
                assert db.execute(
                    'SELECT count(*) FROM board_deletions WHERE done=0'
                ).fetchone() == (0,)
    print(
        'stage65 cascade intent recovery, deepest-first deletion, repeat restart and no duplicate withdrawals passed'
    )


def interrupted_plan(binary, root, sqlite):
    """Separate plan rollback from a failed completion after the plan is durable."""
    notes = root / 'notes'
    members = root / 'members'
    admins = root / 'admins'
    database = root / ('database.sqlite' if sqlite else 'notes.features.sqlite')
    options = ['--database', str(database)] if sqlite else []

    def start():
        return Server(
            binary,
            notes,
            members=members,
            admins=admins if admins.exists() else None,
            options=options,
        )

    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin', True)
    admins.write_text('1\n', encoding='ascii')
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        for board, parent in ((2, 1), (3, 2), (4, 2), (5, 3)):
            spec = f'{board}|{parent}|all|member|Board{board}|test'
            assert cmd(admin, 'BOARDSET ' + spec).startswith(b'BOARD UPDATED')
            assert cmd(admin, f'BOARD {board}').startswith(f'BOARD {board} '.encode())
            post(admin, 'test', 'body')
        assert cmd(admin, 'BOARD 1').startswith(b'BOARD 1 ')
        with closing(sqlite3.connect(database)) as db:
            db.execute(
                "CREATE TRIGGER reject_plan BEFORE INSERT ON board_deletions "
                "WHEN NEW.board=4 BEGIN SELECT RAISE(ABORT,'plan failure'); END"
            )
        assert cmd(admin, 'BOARDDELETEALL 2 CASCADE CONFIRM') == b'ERR settings storage'
        for board in (2, 3, 4, 5):
            assert cmd(admin, f'BOARD {board}').startswith(f'BOARD {board} '.encode())

    with closing(sqlite3.connect(database)) as db, db:
        assert not db.execute('SELECT board FROM board_deletions').fetchall()
        db.execute('DROP TRIGGER reject_plan')
        db.executemany(
            'INSERT INTO board_deletions VALUES(?,1,?,0)', [(2, 1), (4, 2), (5, 3), (3, 2)]
        )
        db.execute('CREATE TABLE completions(board INTEGER)')
        db.execute(
            'CREATE TRIGGER remember_done AFTER UPDATE OF done ON board_deletions '
            'BEGIN INSERT INTO completions VALUES(NEW.board); END'
        )
        db.execute(
            "CREATE TRIGGER reject_done BEFORE UPDATE OF done ON board_deletions "
            "WHEN NEW.board=4 BEGIN SELECT RAISE(ABORT,'completion failure'); END"
        )
    failed = subprocess.run(
        [binary, *options, '--admins', str(admins), '0', str(notes), str(members)],
        capture_output=True,
        timeout=30,
    )
    assert failed.returncode == 1 and b'settings database: cannot open/recover' in failed.stderr
    assert b'LISTEN ' not in failed.stdout
    with closing(sqlite3.connect(database)) as db:
        assert db.execute('SELECT board FROM completions ORDER BY rowid').fetchall() == [(5,), (3,)]
        assert db.execute(
            'SELECT board FROM board_deletions WHERE done=0 ORDER BY board'
        ).fetchall() == [(2,), (4,)]
        db.execute('DROP TRIGGER reject_done')

    for _ in range(2):
        with closing(start()) as server, closing(Client(server.port)) as admin:
            auth(admin, 'admin')
            for board in (2, 3, 4, 5):
                assert cmd(admin, f'BOARD {board}') == b'ERR board unavailable'
        with closing(sqlite3.connect(database)) as db:
            order = db.execute('SELECT board FROM completions ORDER BY rowid').fetchall()
            assert order == [(5,), (3,), (4,), (2,)], order
    print('PASS: cascade plan rollback, ordered completion and retry; SQLite=' + str(sqlite))


if __name__ == '__main__':
    run(sys.argv[1])
    for sqlite in (False, True):
        with tempfile.TemporaryDirectory(prefix='cascade-order-') as directory:
            interrupted_plan(str(Path(sys.argv[1]).resolve()), Path(directory), sqlite)
