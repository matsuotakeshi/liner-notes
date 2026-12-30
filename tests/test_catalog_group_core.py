"""Board-group administration, session invalidation and recovery over sockets."""

from contextlib import closing, ExitStack
from pathlib import Path
import sqlite3
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd


def expect(c, command, wanted):
    got = cmd(c, command)
    assert got == wanted, (command, got, wanted)


def enter(c, number):
    got = cmd(c, f'BOARD {number}')
    assert got.startswith(f'BOARD {number} '.encode()), got


def rights(c, user, group):
    got = cmd(c, f'RIGHTS {user}')
    assert got.startswith(f'RIGHTS {user} LEVEL '.encode()), got
    groups = got.split(b' GROUPS ')[1].split(b' STATUS ')[0].decode().split(',')
    assert groups == [str(group)], got


def register_members(start, admins):
    with closing(start()) as server:
        for name in ('admin', 'sigop', 'alice', 'bob'):
            with closing(Client(server.port)) as session:
                auth(session, name, True)
    admins.write_text('1\n', encoding='ascii')


def configure_groups(admin):
    for spec in (
        '2|1|member|member|Forum|parent',
        '3|2|g10|g10|Child|group',
        '4|1|g10|g10|Other|unmodified',
        '5|3|member|member|Leaf|own ACL',
    ):
        expect(admin, 'BOARDSET ' + spec, ('BOARD UPDATED ' + spec.split('|')[0]).encode())
    expect(admin, 'SIGOP 2 2', b'SIGOP SET 2 2')
    for user in (3, 4):
        assert cmd(admin, f'GROUP {user} 10').startswith(f'RIGHTS {user} '.encode())


def check_delegation_rules(admin, sigop, alice, delegation):
    for session in (sigop, alice):
        expect(session, 'SIGOPGROUP 3 10', b'ERR admin required')
        expect(session, 'BOARDGROUP 3 10 11 CONFIRM', b'ERR admin required')
    for command in (
        'SIGOPGROUP 3 9',
        'SIGOPGROUP 5 10',
        'SIGOPGROUP 3 101',
        'BOARDGROUP 3 9 11 CONFIRM',
        'BOARDGROUP 3 10 10 CONFIRM',
        'BOARDGROUP 3 10 101 CONFIRM',
        'BOARDGROUP 99 10 11 CONFIRM',
    ):
        expect(admin, command, b'ERR command')
    for command in ('SIGOPGROUP 3 10', 'SIGOPGROUP 3 10', 'SIGOPGROUP 4 10'):
        expect(admin, command, b'SIGOP GROUP SAVED')
    assert delegation() == [(3, 10), (4, 10)]
    # The legacy terminal parser rejects zero before Core dispatch.
    # Core-only clear is covered by direct Core/repository tests.
    expect(admin, 'SIGOPGROUP 3 0', b'ERR command')
    assert delegation() == [(3, 10), (4, 10)]
    expect(admin, 'SIGOPGROUP 3 10', b'SIGOP GROUP SAVED')


def move_and_check_sessions(admin, sigop, alice, other_admin, delegation):
    # Membership management still follows current SIGOP + ACL, not
    # merely the existence of an optional delegation record.
    enter(sigop, 3)
    expect(sigop, 'BOARDGROUP 3 10 11 CONFIRM', b'ERR admin required')
    expect(admin, 'BOARDGROUP 3 10 11 CONFIRM', b'BOARD GROUP MOVED')
    for session in (sigop, alice, other_admin):
        session.expect(b'ERR session revoked')
    assert cmd(admin, 'BOARDINFO 3').startswith(b'BOARDSETTING 3|2|g11|g11|')
    assert cmd(admin, 'BOARDINFO 4').startswith(b'BOARDSETTING 4|1|g10|g10|')
    for user in (3, 4):
        rights(admin, user, 11)
    assert delegation() == [(3, 11), (4, 10)]
    # Old-source retry is invalid, not a second migration.
    expect(admin, 'BOARDGROUP 3 10 11 CONFIRM', b'ERR command')


def exercise_group_move(start, delegation):
    with closing(start()) as server, ExitStack() as stack:

        def login(name):
            session = stack.enter_context(closing(Client(server.port)))
            auth(session, name)
            return session

        admin = login('admin')
        configure_groups(admin)
        sigop = login('sigop')
        alice = login('alice')
        other_admin = login('admin')
        check_delegation_rules(admin, sigop, alice, delegation)
        enter(alice, 3)
        article = post(alice, 'before move', 'unchanged body')
        move_and_check_sessions(admin, sigop, alice, other_admin, delegation)
        fresh = login('alice')
        enter(fresh, 3)
        assert read(fresh, article) == (0, 'before move', 'unchanged body\r\n')
        expect(fresh, 'BOARD 4', b'ERR board unavailable')
    return article


def check_saved_article(alice, article):
    enter(alice, 3)
    assert read(alice, article)[2] == 'unchanged body\r\n'


def check_persisted_move(start, article, delegation):
    with (
        closing(start()) as server,
        closing(Client(server.port)) as admin,
        closing(Client(server.port)) as alice,
    ):
        auth(admin, 'admin')
        auth(alice, 'alice')
        check_saved_article(alice, article)
        rights(admin, 3, 11)
        rights(admin, 4, 11)
        assert delegation() == [(3, 11), (4, 10)]


def stage_unfinished_move(features):
    # Simulate a committed migration intent left before journal application.
    # Only this stopped private fixture is edited, never running/BBS data.
    with closing(sqlite3.connect(features)) as db, db:
        db.execute('UPDATE group_moves SET source=11,destination=12,done=0 WHERE board=3')
        assert db.execute('SELECT changes()').fetchone() == (1,)


def check_recovery_twice(start, article, delegation, inspect_features):
    for _ in range(2):
        with (
            closing(start()) as server,
            closing(Client(server.port)) as admin,
            closing(Client(server.port)) as alice,
        ):
            auth(admin, 'admin')
            auth(alice, 'alice')
            assert cmd(admin, 'BOARDINFO 3').startswith(b'BOARDSETTING 3|2|g12|g12|')
            assert cmd(admin, 'BOARDINFO 4').startswith(b'BOARDSETTING 4|1|g10|g10|')
            rights(admin, 3, 12)
            rights(admin, 4, 12)
            check_saved_article(alice, article)
            expect(alice, 'BOARD 4', b'ERR board unavailable')
            assert delegation() == [(3, 12), (4, 10)]
        with inspect_features() as db:
            assert db.execute('SELECT count(*) FROM group_moves WHERE done=0').fetchone() == (
                0,
            )


def check_oversized_acl(admin, inspect_features):
    full = 'l' + '0' * 250 + '1+g9'
    assert len(full) == 255
    for board, read_acl, write_acl in [(6, full, 'g9'), (7, 'g9', full)]:
        spec = f'{board}|1|{read_acl}|{write_acl}|Full|limit'
        expect(admin, 'BOARDSET ' + spec, f'BOARD UPDATED {board}'.encode())
        expect(admin, f'BOARDGROUP {board} 9 100 CONFIRM', b'ERR command')
        assert cmd(admin, f'BOARDINFO {board}').startswith(('BOARDSETTING ' + spec).encode())
    with inspect_features() as db:
        assert (
            db.execute('SELECT board FROM group_moves WHERE board IN (6,7)').fetchall()
            == []
        )


def check_acl_replacement(start, inspect_features):
    # Check the whole replacement before saving a recovery intent. The last
    # group must never be clipped to a different, syntactically valid one.
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        check_oversized_acl(admin, inspect_features)
        # An existing destination on one side must not suppress it on the other.
        expect(admin, 'BOARDSET 8|1|g09+l1+g0100|g9+l2|Merge|both', b'BOARD UPDATED 8')
        expect(admin, 'BOARDGROUP 8 9 100 CONFIRM', b'BOARD GROUP MOVED')
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        assert cmd(admin, 'BOARDINFO 8').startswith(b'BOARDSETTING 8|1|l1+g0100|g100+l2|')


def run(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix='catalog-group-') as directory:
        root = Path(directory)
        store = root / 'notes'
        admins = root / 'admins'
        database = root / 'database.sqlite'
        features = database if sqlite else Path(str(store) + '.features.sqlite')

        def start():
            return Server(
                binary,
                store,
                members=root / 'members',
                language='en',
                admins=admins if admins.exists() else None,
                options=['--database', str(database)] if sqlite else [],
            )

        # sqlite3's transaction context does not close a connection. Release
        # every handle before reopening the server or deleting the fixture.
        def inspect_features():
            return closing(sqlite3.connect(features.as_uri() + '?mode=ro', uri=True))

        def delegation():
            with inspect_features() as db:
                return db.execute('SELECT board,gid FROM delegated ORDER BY board,gid').fetchall()

        register_members(start, admins)
        article = exercise_group_move(start, delegation)
        check_persisted_move(start, article, delegation)
        stage_unfinished_move(features)
        check_recovery_twice(start, article, delegation, inspect_features)
        check_acl_replacement(start, inspect_features)
    print(
        'PASS: scoped delegation, global memberships, session revocation and repeated recovery; SQLite='
        + str(sqlite)
    )


if __name__ == '__main__':
    binary = str(Path(sys.argv[1]).resolve())
    for sqlite in (False, True):
        run(binary, sqlite)
