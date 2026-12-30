"""Real-socket catalog policy/history regression for journals and SQLite."""

from contextlib import closing, ExitStack
from pathlib import Path
import os
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def expect(c, command, wanted):
    got = cmd(c, command)
    assert got == wanted, (command, got, wanted)


def history(c):
    result = []
    cursor = 0
    for _ in range(12):
        page = rows(c, 'BOARDLOG' + (f' {cursor}' if cursor else ''))
        assert page[0] == b'BOARDLOG', page
        result.extend(row for row in page if row.startswith(b'BOARDCHANGE '))
        cursor = int(page[-1].split()[-1])
        if not cursor:
            return result
    raise AssertionError('history cursor did not finish')


def register_members(start, admins):
    with closing(start()) as server:
        for name in ('admin', 'sigop', 'member'):
            with closing(Client(server.port)) as client:
                auth(client, name, True)
    admins.write_text('1\n', encoding='ascii')


def configure_boards(admin):
    for spec in (
        '2|1|all|member|Managed|parent',
        '3|2|all|member|Child|child',
        '4|1|all|member|Outside|outside-secret',
    ):
        expect(admin, 'BOARDSET ' + spec, ('BOARD UPDATED ' + spec.split('|')[0]).encode())
    # Keep the original ACL spelling when decoding and replaying an online change.
    spec = '6|1|g100+l2+g1|u1,u2|Restricted|'
    expect(admin, 'BOARDSET ' + spec, b'BOARD UPDATED 6')
    for invalid in ('g0', 'g101', 'g1+g01', 'g1+', 'l1+l2', 'g1+u2', 'u1,'):
        expect(admin, f'BOARDSET 6|1|all|{invalid}|Rejected|acl', b'ERR catalog syntax')
    expect(admin, 'BOARDINFO 6', ('BOARDSETTING ' + spec).encode())
    expect(admin, 'SIGOP 2 2', b'SIGOP SET 2 2')
    return spec


def check_role_scope(sigop, member):
    expect(sigop, 'BOARDINFO 3', b'BOARDSETTING 3|2|all|member|Child|child')
    expect(sigop, 'BOARDINFO 4', b'ERR admin required')
    expect(member, 'BOARDINFO 2', b'ERR admin required')
    assert rows(member, 'SIGOPS', b'END SIGOPS') == [b'SIGOPS', b'END SIGOPS']
    assert rows(sigop, 'SIGOPS', b'END SIGOPS') == [
        b'SIGOPS',
        b'SIGOP 2 2',
        b'SIGOP 3 0',
        b'END SIGOPS',
    ]


def check_delegated_moves(sigop):
    expect(sigop, 'BOARDSET 5|3|all|member|Created|delegated', b'BOARD UPDATED 5')
    expect(sigop, 'BOARDSET 5|2|all|member|Moved|within scope', b'BOARD UPDATED 5')
    expect(sigop, 'BOARDSET 5|4|all|member|Escape|denied', b'ERR catalog syntax')
    expect(sigop, 'BOARDSET 4|2|all|member|Take over|denied', b'ERR catalog syntax')
    expect(sigop, 'BOARDSET 2|5|all|member|Cycle|denied', b'ERR catalog syntax')
    expect(sigop, 'BOARDINFO 5', b'BOARDSETTING 5|2|all|member|Moved|within scope')


def select_managed_board(sigop):
    response = cmd(sigop, 'BOARD 2')
    assert response.startswith(b'BOARD 2'), response


def check_scoped_history(admin, sigop):
    for i in range(18):
        expect(admin, f'BOARDSET 3|2|all|member|Child {i}|kept', b'BOARD UPDATED 3')
        if i % 5 == 0:
            expect(
                admin, f'BOARDSET 4|1|all|member|Outside {i}|outside-secret', b'BOARD UPDATED 4'
            )
    saved = history(sigop)
    assert len(saved) == 22, saved  # boards 2/3/5, move 5 and 18 edits
    assert b'outside-secret' not in b'\n'.join(saved), saved
    sequence = [int(row.split()[1]) for row in saved]
    assert sequence == sorted(set(sequence), reverse=True), sequence
    expect(sigop, 'BOARDLOG 4294967295', b'ERR command')
    return saved


def check_scope_revocation(admin, sigop, login):
    # Changed scope is rechecked when the next page is requested.
    first = rows(sigop, 'BOARDLOG')
    assert first[-1] != b'END NEXT 0', first
    expect(admin, 'SIGOP 2 NONE', b'SIGOP SET 2 0')
    sigop.close()
    sigop = login('sigop')
    select_managed_board(sigop)
    expect(sigop, 'BOARDLOG ' + first[-1].split()[-1].decode(), b'ERR admin required')
    expect(sigop, 'BOARDINFO 3', b'ERR admin required')
    expect(admin, 'SIGOP 2 2', b'SIGOP SET 2 2')


def check_corrupt_journal(store, admin):
    # Fail after two valid rows: no partial history header or record
    # may escape. This is an isolated temporary journal only.
    journal = Path(str(store) + '.catalog')
    original = journal.read_bytes()
    assert original[:8] == b'LNCAT001' and (len(original) - 8) % 4096 == 0
    offset = len(original) - 3 * 4096 + 28
    with journal.open('r+b') as f:
        f.seek(offset)
        f.write(bytes([original[offset] ^ 1]))
        f.flush()
        os.fsync(f.fileno())
    expect(admin, 'BOARDLOG', b'ERR catalog storage')
    expect(admin, 'BOARDINFO 3', b'ERR catalog storage')


def check_restarted_catalog(start, spec, saved, sqlite, store):
    with closing(start()) as server, ExitStack() as stack:
        admin = stack.enter_context(closing(Client(server.port)))
        auth(admin, 'admin')
        sigop = stack.enter_context(closing(Client(server.port)))
        auth(sigop, 'sigop')
        select_managed_board(sigop)
        expect(sigop, 'BOARDINFO 3', b'BOARDSETTING 3|2|all|member|Child 17|kept')
        expect(sigop, 'BOARDINFO 5', b'BOARDSETTING 5|2|all|member|Moved|within scope')
        expect(admin, 'BOARDINFO 6', ('BOARDSETTING ' + spec).encode())
        assert history(sigop) == saved
        role_rows = rows(sigop, 'SIGOPS', b'END SIGOPS')
        assert b'SIGOP 5 0' in role_rows, role_rows
        if not sqlite:
            check_corrupt_journal(store, admin)


def run(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix='catalog-core-') as directory:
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
                client = stack.enter_context(closing(Client(server.port)))
                auth(client, name)
                return client

            admin = login('admin')
            spec = configure_boards(admin)
            sigop = login('sigop')
            member = login('member')
            check_role_scope(sigop, member)
            check_delegated_moves(sigop)
            select_managed_board(sigop)
            saved = check_scoped_history(admin, sigop)
            check_scope_revocation(admin, sigop, login)
        check_restarted_catalog(start, spec, saved, sqlite, store)
    print('PASS: catalog scopes, pagination, roles and restart; SQLite=' + str(sqlite))


if __name__ == '__main__':
    binary = str(Path(sys.argv[1]).resolve())
    for sqlite in (False, True):
        run(binary, sqlite)
