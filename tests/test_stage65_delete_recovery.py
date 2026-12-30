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


def register_admin(start, admins):
    server = start()
    admin = Client(server.port)
    try:
        auth(admin, 'admin', True)
    finally:
        admin.close()
        server.close()
    admins.write_text('1\n')


def seed_cascade(start):
    server = start()
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        for spec in (
            '2|1|all|member|Parent|parent',
            '3|2|all|member|Child|child',
            '4|1|all|member|Spare|spare',
        ):
            assert cmd(admin, 'BOARDSET ' + spec).startswith(b'BOARD UPDATED')
        cmd(admin, 'BOARD 2')
        post(admin, 'parent', 'body parent')
        cmd(admin, 'BOARD 3')
        post(admin, 'child', 'body child')
        assert cmd(admin, 'BOARDDELETEALL 4 CASCADE CONFIRM') == b'BOARD TREE DELETED'
    finally:
        admin.close()
        server.close()


def commit_deletion_intent(directory):
    with closing(sqlite3.connect(directory / 'notes.features.sqlite')) as db, db:
        db.executemany('INSERT INTO board_deletions VALUES(?,?,?,0)', [(2, 1, 1), (3, 1, 2)])


def check_recovered_tree(start):
    server = start()
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        assert cmd(admin, 'BOARD 2') == b'ERR board unavailable'
        assert cmd(admin, 'BOARD 3') == b'ERR board unavailable'
        assert post(admin, 'survivor', 'root') >= 3
    finally:
        admin.close()
        server.close()


def check_no_pending_deletions(directory):
    with closing(sqlite3.connect(directory / 'notes.features.sqlite')) as db, db:
        assert db.execute(
            'SELECT count(*) FROM board_deletions WHERE done=0'
        ).fetchone() == (0,)


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='delete65-') as tmp:
        directory = Path(tmp)
        admins = directory / 'admins'

        def start():
            return Server(
                binary,
                directory / 'notes',
                members=directory / 'members',
                admins=admins if admins.exists() else None,
            )

        register_admin(start, admins)
        seed_cascade(start)
        commit_deletion_intent(directory)
        before = None
        for _ in range(2):
            check_recovered_tree(start)
            data = (directory / 'notes.extras').read_bytes()
            if before is not None:
                assert data == before
            before = data
            check_no_pending_deletions(directory)
    print(
        'stage65 cascade intent recovery, deepest-first deletion, repeat restart and no duplicate withdrawals passed'
    )


def register_plan_admin(start, admins):
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin', True)
    admins.write_text('1\n', encoding='ascii')


def check_rejected_plan(start, database):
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


def seed_interrupted_plan(database):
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


def check_failed_start(binary, options, admins, notes, members):
    failed = subprocess.run(
        [binary, *options, '--admins', str(admins), '0', str(notes), str(members)],
        capture_output=True,
        timeout=30,
    )
    assert failed.returncode == 1 and b'settings database: cannot open/recover' in failed.stderr
    assert b'LISTEN ' not in failed.stdout


def check_partial_completion(database):
    with closing(sqlite3.connect(database)) as db:
        assert db.execute('SELECT board FROM completions ORDER BY rowid').fetchall() == [(5,), (3,)]
        assert db.execute(
            'SELECT board FROM board_deletions WHERE done=0 ORDER BY board'
        ).fetchall() == [(2,), (4,)]
        db.execute('DROP TRIGGER reject_done')


def check_completion_order(start, database):
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        for board in (2, 3, 4, 5):
            assert cmd(admin, f'BOARD {board}') == b'ERR board unavailable'
    with closing(sqlite3.connect(database)) as db:
        order = db.execute('SELECT board FROM completions ORDER BY rowid').fetchall()
        assert order == [(5,), (3,), (4,), (2,)], order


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

    register_plan_admin(start, admins)
    check_rejected_plan(start, database)

    seed_interrupted_plan(database)
    check_failed_start(binary, options, admins, notes, members)
    check_partial_completion(database)

    for _ in range(2):
        check_completion_order(start, database)
    print('PASS: cascade plan rollback, ordered completion and retry; SQLite=' + str(sqlite))


if __name__ == '__main__':
    run(sys.argv[1])
    for sqlite in (False, True):
        with tempfile.TemporaryDirectory(prefix='cascade-order-') as directory:
            interrupted_plan(str(Path(sys.argv[1]).resolve()), Path(directory), sqlite)
