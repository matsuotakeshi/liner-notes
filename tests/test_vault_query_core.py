"""Vault query Core through real identity/ACL/RAW adapters and both stores."""

from contextlib import closing
from pathlib import Path
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd


def rows(client, text, end=b'END NEXT'):
    client.send((text + '\n').encode())
    result = []
    for _ in range(100):
        row = client.line()
        assert not row.startswith(b'ERR '), (text, row)
        result.append(row)
        if row.startswith(end):
            return result
    raise AssertionError(('missing terminator', text, result))


def expect(client, text, expected):
    actual = cmd(client, text)
    assert actual == expected, (text, actual, expected)


def ids(page):
    return [int(row.split()[1]) for row in page if row.startswith(b'FILEITEM ')]


def pages(client, first, continuation):
    result = []
    for _ in range(20):
        page = rows(client, first)
        result.extend(page)
        cursor = int(page[-1].split()[-1])
        if not cursor:
            return result
        first = continuation.format(cursor)
    raise AssertionError('query cursor did not terminate')


def import_files(root, ctl, vault):
    source = root / 'source'
    source.write_bytes(b'query fixture')
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    for number in range(1, 13):
        subprocess.run(
            [
                ctl,
                'import',
                str(vault),
                str(source),
                f'file{number:02}.LZH',
                f'description {number:02}',
            ],
            check=True,
            capture_output=True,
        )


def register_members(start, admins):
    with (
        closing(start()) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
    ):
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    admins.write_text('1\n', encoding='ascii')


def configure_boards(alice):
    for path in ('-', 'pub', 'pub/leaf', 'private'):
        expect(alice, f'FILEBOARDSET {path}|member|member', b'FILEBOARD UPDATED')
    for number, path in ((1, 'pub'), (2, 'pub/leaf'), (3, 'private')):
        expect(alice, f'FILECATEGORY {number} {path}', f'FILE CATEGORY {number}'.encode())
    expect(alice, 'FILEBOARDNAME pub/leaf|Leaf title', b'FILEBOARD UPDATED')
    expect(alice, 'FILEBOARDSET private|none|none', b'FILEBOARD UPDATED')


def check_recursive_queries(bob):
    listed = pages(bob, 'FILES', 'FILES {}')
    assert ids(listed) == [1, 2] + list(range(4, 13)), listed
    assert b'file03' not in b'\n'.join(listed)
    scoped = rows(bob, 'FILESEARCH pub|*.lzh')
    assert ids(scoped) == [1, 2], scoped
    assert ids(rows(bob, 'FILESIN pub')) == [1, 2]
    assert ids(rows(bob, 'FILENEWS pub|2000-01-01')) == [1, 2]


def check_empty_page(bob):
    # An empty time-window page still has a continuation from its scan.
    empty = rows(bob, 'FILENEWS @0:0')
    cursor = int(empty[-1].split()[-1])
    assert not ids(empty) and cursor, empty
    assert not ids(rows(bob, f'FILENEWSFROM {cursor} @0:0'))


def check_denied_queries(bob):
    expect(bob, 'FILENEWS private|invalid-date', b'ERR vault denied')
    expect(bob, 'FILESEARCH private|*', b'ERR vault denied')
    expect(bob, 'FILE 3', b'ERR no file')
    expect(bob, 'FILEAUDIT', b'ERR vault denied')


def check_visible_details(bob):
    detail = rows(bob, 'FILE 1', b'END FILE')
    assert b'NAME file01.LZH' in detail and b'PROTOCOL UNKNOWN' in detail, detail
    children = rows(bob, 'FILECHILDREN pub', b'END CHILDREN NEXT')
    assert b'CHILD 1 pub/leaf|Leaf title' in children, children
    board_rows = pages(bob, 'FILEBOARDS', 'FILEBOARDS {}')
    assert b'private' not in b'\n'.join(board_rows)
    categories = pages(bob, 'FILECATEGORIES', 'FILECATEGORIES {}')
    assert b'private' not in b'\n'.join(categories)


def check_batch_and_revocation(alice, bob):
    # MATCH uses exactly the current (root) board, not its descendants.
    expect(bob, 'BATCH MATCH *.lzh', b'BATCH 9 4,5,6,7,8,9,10,11,12')
    expect(alice, 'FILEHIDE 1 CONFIRM', b'FILE HIDDEN 1')
    expect(bob, 'FILE 1', b'ERR no file')
    assert ids(rows(bob, 'FILESIN pub')) == [2]
    expect(alice, 'FILEBOARDSET pub|none|none', b'FILEBOARD UPDATED')
    expect(bob, 'FILESEARCH pub|*', b'ERR vault denied')
    expect(bob, 'FILECHILDREN pub', b'ERR vault denied')
    expect(bob, 'FILE 2', b'ERR no file')


def check_admin_audit(alice):
    audit = pages(alice, 'FILEAUDIT', 'FILEAUDIT {}')
    assert any(row.startswith(b'VEVENT ') for row in audit)


def check_vault_queries(start):
    with (
        closing(start()) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
        closing(Client(server.port)) as guest,
    ):
        auth(alice, 'alice')
        auth(bob, 'bob')
        expect(guest, 'FILES', b'ERR login required')
        configure_boards(alice)
        check_recursive_queries(bob)
        check_empty_page(bob)
        check_denied_queries(bob)
        check_visible_details(bob)
        check_batch_and_revocation(alice, bob)
        check_admin_audit(alice)


def check_restarted_access(start):
    with closing(start()) as server, closing(Client(server.port)) as bob:
        auth(bob, 'bob')
        assert ids(pages(bob, 'FILES', 'FILES {}')) == list(range(4, 13))
        expect(bob, 'FILE 1', b'ERR no file')
        expect(bob, 'FILESEARCH pub|*', b'ERR vault denied')


def run(binary, ctl, sqlite):
    with tempfile.TemporaryDirectory(prefix='vault-query-core-') as directory:
        root = Path(directory)
        vault, admins = root / 'vault', root / 'admins'
        import_files(root, ctl, vault)

        def start():
            return Server(
                binary,
                root / 'notes',
                members=root / 'members',
                vault=vault,
                language='en',
                admins=admins if admins.exists() else None,
                options=['--database', str(root / 'store.sqlite')] if sqlite else [],
            )

        register_members(start, admins)
        check_vault_queries(start)
        check_restarted_access(start)
    print(
        'PASS: vault queries, identity/ACL/privacy, continuation, batch scope, restart; '
        + ('SQLite' if sqlite else 'journals')
    )


if __name__ == '__main__':
    binary, ctl = (str(Path(arg).resolve()) for arg in sys.argv[1:3])
    for sqlite in (False, True):
        run(binary, ctl, sqlite)
