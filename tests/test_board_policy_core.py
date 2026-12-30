"""Socket regression for managed policy/guide/password/retention services."""

from contextlib import closing, ExitStack
from pathlib import Path
import sys
import tempfile
import time
from test_board import Server, post, read
from test_catalog import boards
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows
from test_stage60 import password, enter

SECRET = 'Policy-Core-Test-Only-8872'


def expect(c, command, wanted):
    # Password prompts share the one-second post-login credential throttle.
    # Wait before exercising ACLs; ERR try later must not count as ACL denial.
    if command.startswith('BOARDPASS ') and len(command.split()) == 2:
        time.sleep(1.05)
    got = cmd(c, command)
    assert got == wanted, (command, got, wanted)


def check_option_boundaries(manager):
    """Validate each column independently before saving any part of a change."""
    expect(manager, 'BOARDOPTIONS 3 MENU 0 0 0 0', b'BOARD OPTIONS SAVED')
    expect(
        manager,
        'BOARDOPTIONS 3',
        b'BOARDOPTIONS 3 MENU ORDER 0 ARTICLES 0 BYTES 0 LOG 0 PASSWORD OFF',
    )
    expect(
        manager,
        'BOARDOPTIONS 3 BOARD 4294967295 2147483646 1099511627776 100000',
        b'BOARD OPTIONS SAVED',
    )
    for options in (
        'OTHER 1 0 0 0',
        'BOARD 01 0 0 0',
        'BOARD +1 0 0 0',
        'BOARD 1  0 0 0',
        'BOARD 1 2147483647 0 0',
        'BOARD 1 0 1099511627777 0',
        'BOARD 1 0 0 100001',
        'BOARD 1 0 0 0 extra',
    ):
        expect(manager, 'BOARDOPTIONS 3 ' + options, b'ERR command')
    expect(
        manager,
        'BOARDOPTIONS 3',
        b'BOARDOPTIONS 3 BOARD ORDER 4294967295 ARTICLES 2147483646 '
        b'BYTES 1099511627776 LOG 100000 PASSWORD OFF',
    )


def check_combined_retention(admin, article, outside, store, sqlite):
    """Neither board reaches 64 excess records on its own."""
    expect(admin, 'BOARDOPTIONS 3 BOARD 7 0 0 2', b'BOARD OPTIONS SAVED')
    expect(admin, 'BOARDOPTIONS 4 BOARD 4 0 0 2', b'BOARD OPTIONS SAVED')
    assert cmd(admin, 'BOARD 3').startswith(b'BOARD 3')
    for _ in range(33):
        assert read(admin, article)[2] == 'original body\r\n'
    assert cmd(admin, 'BOARD 4').startswith(b'BOARD 4')
    for _ in range(32):
        assert read(admin, outside)[2] == 'outside body\r\n'

    def sequences(board):
        return [
            int(row.split()[1])
            for row in rows(admin, f'BOARDACCESS {board}')
            if row.startswith(b'ACCESSROW ')
        ]

    # Board 3 has 31 excess rows and board 4 has 32 after its initial pair.
    path = Path(str(store) + '.boardaccess')
    assert sequences(3) == [35, 34]
    assert sequences(4) == [67, 66]
    if not sqlite:
        assert path.stat().st_size == 8 + 67 * 4096
    assert read(admin, outside)[2] == 'outside body\r\n'
    assert sequences(3) == [2, 1]
    assert sequences(4) == [4, 3]
    if not sqlite:
        assert path.stat().st_size == 8 + 4 * 4096

    # A changed limit forces a second compaction below the automatic threshold.
    expect(admin, 'BOARDOPTIONS 4 BOARD 4 0 0 1', b'BOARD OPTIONS SAVED')
    assert sequences(3) == [2, 1]
    assert sequences(4) == [3]
    return rows(admin, 'BOARDACCESS 3'), rows(admin, 'BOARDACCESS 4')


def board_ids(client):
    return [int(row.split()[0][1:]) for row in boards(client)]


def check_board_order(admin, member):
    # Board 1 leads the walk even if other roots sort before it.
    expect(admin, 'BOARDSET 5|0|u1|member|Private root|test', b'BOARD UPDATED 5')
    expect(admin, 'BOARDSET 6|0|all|member|Public root|test', b'BOARD UPDATED 6')
    for board, order, keep in (
        (1, 4294967295, 1000),
        (2, 4294967295, 1000),
        (4, 4294967295, 1),
        (5, 0, 1000),
        (6, 0, 1000),
    ):
        expect(admin, f'BOARDOPTIONS {board} BOARD {order} 0 0 {keep}', b'BOARD OPTIONS SAVED')

    # Equal sibling orders use IDs. Finish the subtree before visiting the next sibling.
    assert board_ids(admin) == [1, 2, 3, 4, 5, 6]
    assert board_ids(member) == [1, 2, 3, 4, 6]
    expect(admin, 'BOARDOPTIONS 4 BOARD 0 0 0 1', b'BOARD OPTIONS SAVED')
    assert board_ids(admin) == [1, 4, 2, 3, 5, 6]
    assert board_ids(member) == [1, 4, 2, 3, 6]
    expect(admin, 'BOARDDELETE 5 CONFIRM', b'BOARD DELETED')
    assert board_ids(admin) == [1, 4, 2, 3, 6]


def register_members(start, admins):
    with closing(start()) as server:
        for name in ('admin', 'manager', 'member'):
            with closing(Client(server.port)) as session:
                auth(session, name, True)
    admins.write_text('1\n', encoding='ascii')


def delegate_board_tree(administrator):
    for value in (
        '2|1|all|member|Parent|parent',
        '3|2|all|member|Child|child',
        '4|1|all|member|Outside|outside',
    ):
        expect(administrator, 'BOARDSET ' + value, ('BOARD UPDATED ' + value.split('|')[0]).encode())
    expect(administrator, 'SIGOP 2 2', b'SIGOP SET 2 2')


def check_management_scope(manager, member):
    check_option_boundaries(manager)
    expect(manager, 'BOARDOPTIONS 3 BOARD 7 0 0 3', b'BOARD OPTIONS SAVED')
    expect(
        manager,
        'BOARDOPTIONS 3',
        b'BOARDOPTIONS 3 BOARD ORDER 7 ARTICLES 0 BYTES 0 LOG 3 PASSWORD OFF',
    )
    for command in ('BOARDOPTIONS 4', 'BOARDPASS 4', 'INFOEDIT 4', 'BOARDACCESS 4'):
        expect(manager, command, b'ERR admin required')
    expect(member, 'BOARDOPTIONS 3', b'ERR admin required')


def check_saved_guide(reader):
    guide = rows(reader, 'INFO 3', b'END INFO')
    assert 'Managed guide 日本語'.encode() in guide, guide
    assert guide[guide.index('Managed guide 日本語'.encode()) + 1] == b'Second line', guide


def edit_guide(manager, member):
    expect(manager, 'INFOEDIT 3', b'BOARD INFO EDIT')
    manager.send('Managed guide 日本語\r\nSecond line\r\n'.encode())
    expect(manager, '/save', b'BOARD INFO SAVED')
    check_saved_guide(member)


def enable_parent_password(manager, member):
    password(manager, 2, SECRET)
    expect(
        manager,
        'BOARDOPTIONS 2',
        b'BOARDOPTIONS 2 BOARD ORDER 2 ARTICLES 0 BYTES 0 LOG 1000 PASSWORD ON',
    )
    enter(member, 3, SECRET)


def check_two_access_rows(viewer):
    assert (
        len([r for r in rows(viewer, 'BOARDACCESS 3') if r.startswith(b'ACCESSROW ')]) == 2
    )


def check_initial_pruning(manager, member, article, store, sqlite):
    expect(manager, 'BOARDOPTIONS 3 MENU 7 0 0 3', b'ERR board not empty')
    for _ in range(5):
        assert read(member, article)[2] == 'original body\r\n'
    log = rows(manager, 'BOARDACCESS 3')
    events = [r for r in log if r.startswith(b'ACCESSROW ')]
    assert len(events) == 3 and all(b' R ' in row for row in events), log
    expect(manager, 'BOARDOPTIONS 3 BOARD 7 0 0 2', b'BOARD OPTIONS SAVED')
    check_two_access_rows(manager)
    expect(member, 'BOARDACCESS 3', b'ERR admin required')
    # Force pruning is durable, not merely a display filter.
    if not sqlite:
        assert Path(str(store) + '.boardaccess').stat().st_size == 8 + 2 * 4096


def setup_managed_board(start, store, sqlite):
    with closing(start()) as server, ExitStack() as stack:

        def login(name):
            session = stack.enter_context(closing(Client(server.port)))
            auth(session, name)
            return session

        administrator = login('admin')
        delegate_board_tree(administrator)
        manager = login('manager')
        member = login('member')
        check_management_scope(manager, member)
        edit_guide(manager, member)
        enable_parent_password(manager, member)
        article = post(member, 'retained article', 'original body')
        check_initial_pruning(manager, member, article, store, sqlite)
    return article


def check_restored_policy(manager, member):
    expect(
        manager,
        'BOARDOPTIONS 3',
        b'BOARDOPTIONS 3 BOARD ORDER 7 ARTICLES 0 BYTES 0 LOG 2 PASSWORD OFF',
    )
    check_two_access_rows(manager)
    enter(member, 3, SECRET)
    check_saved_guide(member)


def check_overflow_boundary(store, member, article, manager, sqlite):
    log_path = Path(str(store) + '.boardaccess')
    for _ in range(63):
        assert read(member, article)[2] == 'original body\r\n'
    if not sqlite:
        assert log_path.stat().st_size == 8 + 66 * 4096
    assert read(member, article)[2] == 'original body\r\n'
    if not sqlite:
        assert log_path.stat().st_size == 8 + 3 * 4096
    reads = [
        row.split()
        for row in rows(manager, 'BOARDACCESS 3')
        if row.startswith(b'ACCESSROW ')
    ]
    assert [row[1:5] for row in reads] == [
        [b'3', str(article).encode(), b'3', b'R'],
        [b'2', str(article).encode(), b'3', b'R'],
    ], reads


def reset_policy(manager):
    expect(manager, 'BOARDPASS 2 NONE CONFIRM', b'BOARD PASSWORD SAVED')
    expect(
        manager,
        'BOARDOPTIONS 2',
        b'BOARDOPTIONS 2 BOARD ORDER 2 ARTICLES 0 BYTES 0 LOG 1000 PASSWORD OFF',
    )
    expect(manager, 'BOARDOPTIONS 3 BOARD 7 0 0 0', b'BOARD OPTIONS SAVED')
    assert rows(manager, 'BOARDACCESS 3') == [b'BOARDACCESS 3', b'END NEXT 0']


def check_policy_restart(start, article, store, sqlite):
    with closing(start()) as server, ExitStack() as stack:
        administrator = stack.enter_context(closing(Client(server.port)))
        auth(administrator, 'admin')
        manager = stack.enter_context(closing(Client(server.port)))
        auth(manager, 'manager')
        member = stack.enter_context(closing(Client(server.port)))
        auth(member, 'member')
        check_restored_policy(manager, member)
        # Another board's post must survive automatic and forced retention.
        assert cmd(administrator, 'BOARD 4').startswith(b'BOARD 4')
        outside = post(administrator, 'outside article', 'outside body')
        check_overflow_boundary(store, member, article, manager, sqlite)
        other = rows(administrator, 'BOARDACCESS 4')
        assert len(other) == 3 and other[1].startswith(
            f'ACCESSROW 1 {outside} 1 P '.encode()
        ), other
        reset_policy(manager)
        expect(administrator, 'SIGOP 2 NONE', b'SIGOP SET 2 0')
        manager.close()
        manager = stack.enter_context(closing(Client(server.port)))
        auth(manager, 'manager')
        for command in ('BOARDOPTIONS 3', 'BOARDPASS 2', 'INFOEDIT 3', 'BOARDACCESS 3'):
            expect(manager, command, b'ERR admin required')
        assert rows(administrator, 'BOARDACCESS 4') == other
    return outside, other


def check_retention_after_reset(start, other, outside, article, store, sqlite):
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        assert rows(admin, 'BOARDACCESS 4') == other
        assert rows(admin, 'BOARDACCESS 3') == [b'BOARDACCESS 3', b'END NEXT 0']
        assert cmd(admin, 'BOARD 4').startswith(b'BOARD 4')
        assert read(admin, outside)[2] == 'outside body\r\n'
        after = rows(admin, 'BOARDACCESS 4')
        assert after[1].startswith(f'ACCESSROW 2 {outside} 1 R '.encode()), after
        assert after[2:] == other[1:], after
        saved = check_combined_retention(admin, article, outside, store, sqlite)
    return saved


def check_retention_and_order_after_restart(start, saved):
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        assert rows(admin, 'BOARDACCESS 3') == saved[0]
        assert rows(admin, 'BOARDACCESS 4') == saved[1]
        with closing(Client(server.port)) as member:
            auth(member, 'member')
            check_board_order(admin, member)
    with closing(start()) as server, closing(Client(server.port)) as admin:
        auth(admin, 'admin')
        assert board_ids(admin) == [1, 4, 2, 3, 6]


def run(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix='policy-core-') as directory:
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
        article = setup_managed_board(start, store, sqlite)
        outside, other = check_policy_restart(start, article, store, sqlite)
        saved = check_retention_after_reset(start, other, outside, article, store, sqlite)
        check_retention_and_order_after_restart(start, saved)
        print(f'PASS: sibling ties, ACLs, reorder and deletion on restart; SQLite={sqlite}')
        print(f'PASS: combined access overflow across two boards and forced reset; SQLite={sqlite}')
        print(f'PASS: cross-board access retention at 63/64, reset and restart; SQLite={sqlite}')
        if not sqlite:
            assert SECRET.encode() not in Path(str(store) + '.boardpolicy').read_bytes()
    print(
        'PASS: policy management, inherited password, guide, retention and restart; SQLite='
        + str(sqlite)
    )


if __name__ == '__main__':
    binary = str(Path(sys.argv[1]).resolve())
    for sqlite in (False, True):
        run(binary, sqlite)
