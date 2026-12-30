"""Destructive board services through sockets, journal/SQLite and restart."""

from contextlib import closing, ExitStack
from pathlib import Path
import subprocess
import sys
import tempfile
from test_board import Server, post, read
from test_log_retention import data, record
from test_runtime import Client
from test_members import auth, unread
from test_notes import tree
from test_stage58 import cmd, rows


def expect(client, command, wanted):
    got = cmd(client, command)
    assert got == wanted, (command, got, wanted)


def board(client, number):
    got = cmd(client, f'BOARD {number}')
    assert got.startswith(f'BOARD {number} '.encode()), got


def check_branch(client, child, leaf):
    # The detached reply is now a root. No former sibling belongs to its tree.
    ids = [int(row.split()[0][1:]) for row in tree(client, child)]
    assert ids == [child, leaf], ids
    assert read(client, child) == (0, 'child', 'child body\r\n')
    assert read(client, leaf) == (child, 'leaf', 'leaf body\r\n')


def move_at_same_boundary(client, root):
    """The detached reply visited board 8 under its former root."""
    for number in (8, 9):
        expect(
            client,
            f'BOARDSET {number}|1|all|member|Board{number}|test',
            f'BOARD UPDATED {number}'.encode(),
        )
    branch = post(client, 'branch', 'before moves', root)
    nested = post(client, 'nested', 'same history', branch)
    expect(client, f'MOVE {root} 8 CONFIRM', f'THREAD MOVED {root} 8'.encode())
    board(client, 8)
    assert read(client, branch) == (root, 'branch', 'before moves\r\n')
    assert read(client, nested) == (branch, 'nested', 'same history\r\n')
    expect(client, f'MOVE {root} 3 CONFIRM', f'THREAD MOVED {root} 3'.encode())
    board(client, 3)
    expect(client, f'MOVEBRANCH {branch} 9 CONFIRM', f'THREAD MOVED {branch} 9'.encode())
    late = post(client, 'late', 'after moves', root)
    return branch, nested, late


def reject_early_location(binary, store, members, branch, nested, late):
    """A later reply cannot inherit a trip its root made before the reply existed."""
    path = store.with_suffix('.boardaccess')
    saved = path.read_bytes()
    # A successful lookup must not grant a different article or board the same history.
    visited = [record('R', 1, branch, '8', 1), record('R', 1, nested, '8', 2)]
    missing = record('R', 1, late, '8', 3)
    wrong_board = record('R', 1, nested, '1', 3)
    try:
        for events in ([missing], [*visited, missing], [*visited, wrong_board]):
            invalid = data(b'LNBACC01', events)
            path.write_bytes(invalid)
            result = subprocess.run(
                [binary, '0', str(store), str(members)], capture_output=True, timeout=10
            )
            assert result.returncode and b'board access: unknown article/location' in result.stderr
            assert path.read_bytes() == invalid
    finally:
        path.write_bytes(saved)


def register_members(start, admins):
    with closing(start()) as server:
        for name in ('admin', 'sigop', 'member'):
            with closing(Client(server.port)) as c:
                auth(c, name, True)
    admins.write_text('1\n', encoding='ascii')


def configure_boards(admin):
    for n, parent in ((2, 1), (3, 1), (4, 2), (5, 1), (6, 1), (7, 4)):
        expect(
            admin,
            f'BOARDSET {n}|{parent}|all|member|Board{n}|test',
            f'BOARD UPDATED {n}'.encode(),
        )
    expect(admin, 'SIGOP 2 2', b'SIGOP SET 2 2')


def seed_thread(admin):
    expect(admin, 'BOARDOPTIONS 6 MENU 6 0 0 1000', b'BOARD OPTIONS SAVED')
    board(admin, 2)
    first = post(admin, 'root', 'root body')
    child = post(admin, 'child', 'child body', first)
    leaf = post(admin, 'leaf', 'leaf body', child)
    hidden = post(admin, 'hidden', 'hidden body', first)
    removed = post(admin, 'removed', 'removed body', first)
    unrelated = post(admin, 'other root', 'other body')
    expect(admin, f'HIDE {hidden}', f'HIDDEN SAVED {hidden}'.encode())
    expect(admin, f'WITHDRAW {removed} CONFIRM', f'WITHDRAW SAVED {removed}'.encode())
    expect(admin, f'SEEN {child}', f'SEEN {child}'.encode())
    return first, child, leaf, hidden, removed, unrelated


def check_non_admin_denials(sigop, member, first, child):
    for c in (sigop, member):
        board(c, 2)
        for command in (
            f'MOVE {first} 3 CONFIRM',
            f'MOVEBRANCH {child} 3 CONFIRM',
            'BOARDDELETE 4 CONFIRM',
            'BOARDDELETEALL 2 CASCADE CONFIRM',
        ):
            expect(c, command, b'ERR admin required')


def check_board_removal(admin):
    expect(admin, 'BOARDDELETE 1 CONFIRM', b'ERR board not empty')
    expect(admin, 'BOARDDELETEALL 1 CASCADE CONFIRM', b'ERR command')
    expect(admin, 'BOARDDELETE 2 CONFIRM', b'ERR board not empty')
    expect(admin, 'BOARDDELETE 4 CONFIRM', b'ERR board not empty')
    expect(admin, 'BOARDDELETE 5 CONFIRM', b'BOARD DELETED')
    expect(admin, 'BOARDSET 5|1|all|member|Reuse|no', b'ERR catalog syntax')


def check_move_limits(admin, child, first):
    board(admin, 3)
    existing = post(admin, 'existing', 'existing body')
    board(admin, 2)
    for command in (
        f'MOVE {child} 3 CONFIRM',
        f'MOVE {first} 2 CONFIRM',
        f'MOVE {first} 6 CONFIRM',
        f'MOVE {first} 5 CONFIRM',
    ):
        expect(admin, command, b'ERR move target')
    expect(admin, 'BOARDOPTIONS 3 BOARD 3 2 0 1000', b'BOARD OPTIONS SAVED')
    expect(admin, f'MOVEBRANCH {child} 3 CONFIRM', b'ERR board full')
    expect(admin, 'BOARDOPTIONS 3 BOARD 3 3 1 1000', b'BOARD OPTIONS SAVED')
    expect(admin, f'MOVEBRANCH {child} 3 CONFIRM', b'ERR board full')
    expect(admin, 'BOARDOPTIONS 3 BOARD 3 3 0 1000', b'BOARD OPTIONS SAVED')
    return existing


def check_detached_branch(admin, member, first, child, leaf, existing):
    # Prime both answers in the same worker. The move alone changes ancestry.
    assert leaf in unread(member)
    expect(admin, f'HIDE {first}', f'HIDDEN SAVED {first}'.encode())
    expect(member, f'READ {leaf}', f'HIDDEN {leaf} PARENT {child}'.encode())
    assert leaf not in unread(member)
    expect(admin, f'MOVEBRANCH {child} 3 CONFIRM', f'THREAD MOVED {child} 3'.encode())
    expect(member, f'READ {first}', f'HIDDEN {first} PARENT 0'.encode())
    board(member, 3)
    assert leaf in unread(member)
    check_branch(member, child, leaf)
    expect(admin, f'RESTORE {first}', f'RESTORED {first}'.encode())
    expect(member, f'READ {first}', b'ERR no article')
    expect(admin, f'READ {child}', b'ERR no article')
    board(admin, 3)
    assert child not in unread(admin)
    assert read(admin, child) == (0, 'child', 'child body\r\n')
    assert read(admin, leaf) == (child, 'leaf', 'leaf body\r\n')
    assert read(admin, existing)[2] == 'existing body\r\n'


def check_root_move(admin, first, unrelated, hidden, removed, child):
    expect(admin, 'BOARDOPTIONS 3 BOARD 3 0 0 1000', b'BOARD OPTIONS SAVED')
    board(admin, 2)
    expect(admin, f'MOVE {first} 3 CONFIRM', f'THREAD MOVED {first} 3'.encode())
    assert read(admin, unrelated)[2] == 'other body\r\n'
    expect(admin, f'READ {first}', b'ERR no article')
    board(admin, 3)
    assert read(admin, first) == (0, 'root', 'root body\r\n')
    expect(admin, f'READ {hidden}', f'HIDDEN {hidden} PARENT {first}'.encode())
    assert cmd(admin, f'READ {removed}').startswith(f'WITHDRAWN {removed} '.encode())
    expect(admin, f'RESTORE {hidden}', f'RESTORED {hidden}'.encode())
    assert read(admin, hidden) == (first, 'hidden', 'hidden body\r\n')
    # Access records remain attached to their original board.
    assert any(
        row.split()[2] == str(child).encode()
        for row in rows(admin, 'BOARDACCESS 2')
        if row.startswith(b'ACCESSROW ')
    )


def post_between_moves(admin, existing):
    # A later reply belongs to the board at the time of the reply.
    # Replay must not apply the return move before the reply exists.
    expect(admin, f'MOVE {existing} 4 CONFIRM', f'THREAD MOVED {existing} 4'.encode())
    expect(admin, f'READ {existing}', b'ERR no article')
    board(admin, 4)
    during = post(admin, 'between moves', 'on board four', existing)
    expect(admin, f'MOVE {existing} 3 CONFIRM', f'THREAD MOVED {existing} 3'.encode())
    expect(admin, f'READ {during}', b'ERR no article')
    board(admin, 3)
    after = post(admin, 'after moves', 'back on three', during)
    return during, after


def check_intermediate_board(admin, during):
    board(admin, 4)
    expect(admin, f'READ {during}', b'ERR no article')
    assert any(
        row.split()[2] == str(during).encode() and row.split()[4] == b'P'
        for row in rows(admin, 'BOARDACCESS 4')
        if row.startswith(b'ACCESSROW ')
    )
    board(admin, 3)


def check_cascade(admin, leaf):
    expect(admin, 'BOARDDELETEALL 2 CASCADE CONFIRM', b'BOARD TREE DELETED')
    for ident in (2, 4, 7):
        expect(admin, f'BOARD {ident}', b'ERR board unavailable')
    board(admin, 3)
    assert read(admin, leaf)[2] == 'leaf body\r\n'


def check_restart_after_cascade(start, child, leaf, during, existing, after):
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        for ident in (2, 4, 5, 7):
            expect(admin, f'BOARD {ident}', b'ERR board unavailable')
        expect(admin, 'BOARDSET 2|1|all|member|Reuse|no', b'ERR catalog syntax')
        board(admin, 3)
        check_branch(admin, child, leaf)
        assert read(admin, during) == (existing, 'between moves', 'on board four\r\n')
        assert read(admin, after) == (during, 'after moves', 'back on three\r\n')
        recent = post(admin, 'next', 'after restart')
        assert recent > after
        branch, nested, late = move_at_same_boundary(admin, recent)
    return recent, branch, nested, late


def check_detached_history(start, branch, nested, late, recent):
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        board(admin, 9)
        assert read(admin, branch) == (0, 'branch', 'before moves\r\n')
        assert read(admin, nested) == (branch, 'nested', 'same history\r\n')
        board(admin, 3)
        assert read(admin, late) == (recent, 'late', 'after moves\r\n')
        visits = {
            int(row.split()[2])
            for row in rows(admin, 'BOARDACCESS 8')
            if row.startswith(b'ACCESSROW ') and row.split()[4] == b'R'
        }
        assert {branch, nested} <= visits and late not in visits


def run(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix='topology-core-') as directory:
        root = Path(directory)
        store = root / 'notes'
        admins = root / 'admins'

        def start():
            return Server(
                binary,
                store,
                members=root / 'members',
                language='en',
                admins=admins if admins.exists() else None,
                options=['--database', str(root / 'database.sqlite')] if sqlite else [],
            )

        register_members(start, admins)
        with closing(start()) as server, ExitStack() as stack:

            def login(name):
                c = stack.enter_context(closing(Client(server.port)))
                auth(c, name)
                return c

            admin = login('admin')
            configure_boards(admin)
            sigop = login('sigop')
            member = login('member')
            first, child, leaf, hidden, removed, unrelated = seed_thread(admin)
            check_non_admin_denials(sigop, member, first, child)
            check_board_removal(admin)
            existing = check_move_limits(admin, child, first)
            check_detached_branch(admin, member, first, child, leaf, existing)
            check_root_move(admin, first, unrelated, hidden, removed, child)
            during, after = post_between_moves(admin, existing)
        with closing(start()) as server, closing(Client(server.port)) as admin:
            auth(admin, 'admin')
            check_intermediate_board(admin, during)
            for ident, parent, title, body in (
                (existing, 0, 'existing', 'existing body'),
                (during, existing, 'between moves', 'on board four'),
                (after, during, 'after moves', 'back on three'),
                (first, 0, 'root', 'root body'),
                (child, 0, 'child', 'child body'),
                (leaf, child, 'leaf', 'leaf body'),
                (hidden, first, 'hidden', 'hidden body'),
            ):
                assert read(admin, ident) == (parent, title, body + '\r\n')
            assert cmd(admin, f'READ {removed}').startswith(f'WITHDRAWN {removed} '.encode())
            check_cascade(admin, leaf)
        recent, branch, nested, late = check_restart_after_cascade(
            start, child, leaf, during, existing, after
        )
        check_detached_history(start, branch, nested, late, recent)
        if not sqlite:
            reject_early_location(binary, store, root / 'members', branch, nested, late)
            print('PASS: rejected access before the reply existed without rewriting history')
            print('PASS: detached history checks both article and board after successful reads')
    print(f'PASS: tied move boundaries and detached reply history on restart; SQLite={sqlite}')
    print('PASS: round-trip moves, intervening replies and source deletion; SQLite=' + str(sqlite))
    print('PASS: detached branch visibility, unread, tree and restart; SQLite=' + str(sqlite))
    print(
        'PASS: move/branch/delete/cascade authority, quotas, IDs and restart; SQLite=' + str(sqlite)
    )


if __name__ == '__main__':
    binary = str(Path(sys.argv[1]).resolve())
    for sqlite in (False, True):
        run(binary, sqlite)
