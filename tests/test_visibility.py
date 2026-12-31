"""Ancestor visibility on ordinary boards, including counts and deep threads."""

import sys
import tempfile
import hashlib
from pathlib import Path
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, unread
from test_moderation import expect, inspect
from test_notes import page, navigate


def register_admin(binary, directory):
    server = Server(binary, directory / 'notes', members=directory / 'members')
    admin = Client(server.port)
    auth(admin, 'admin', True)
    admin.close()
    server.close()
    (directory / 'admins').write_text('1\n')


def post_thread(bob):
    root = post(bob, 'root-secret', 'root-body-secret')
    hidden = post(bob, 'child-secret', 'child-body-secret', root)
    grandchild = post(bob, 'grand-secret', 'grand-body-secret', hidden)
    sibling = post(bob, 'visible-sibling', 'visible-body', root)
    return root, hidden, grandchild, sibling


def check_hidden_branch(admin, bob, root, hidden, grandchild, sibling):
    expect(admin, f'HIDE {hidden}', f'HIDDEN SAVED {hidden}')
    heading, rows, _ = page(bob, 'NOTES')
    assert heading == b'NOTES 1' and b'replies=1 latest=4' in rows[0], (heading, rows)
    read(bob, root)
    navigate(bob, 'CHILD', sibling)
    expect(bob, 'PREV', 'ERR no neighbour')
    # Navigation may leave a now-hidden selection but must not display it.
    expect(bob, f'READ {grandchild}', f'HIDDEN {grandchild} PARENT {hidden}')
    navigate(bob, 'PARENT', root)
    expect(bob, f'READ {hidden}', f'HIDDEN {hidden} PARENT {root}')
    navigate(bob, 'NEXT', sibling)
    expect(bob, 'NEXT', 'ERR no neighbour')
    navigate(bob, 'PARENT', root)  # a failed move preserves the current article
    assert unread(bob) == [root, sibling]


def check_hidden_results(bob):
    for command in (
        'LIST',
        'NOTES',
        'TREE 1',
        'SEARCH secret',
        'FIND ALL * secret',
        'NEWS ALL 2000-01-01',
    ):
        heading, rows, _ = page(bob, command)
        assert not rows, (command, heading, rows)
    assert unread(bob) == []
    expect(bob, 'GET 3', 'ERR no article')
    expect(bob, 'REPLY 3 denied', 'ERR article hidden')


def check_withdrawal(admin, bob, root, hidden, grandchild, sibling):
    expect(admin, f'RESTORE {hidden}', f'RESTORED {hidden}')
    expect(bob, f'WITHDRAW {root} CONFIRM', f'WITHDRAW SAVED {root}')
    expect(admin, f'RESTORE {root}', 'ERR article withdrawn')
    for ident in (hidden, grandchild, sibling):
        expect(
            bob,
            f'READ {ident}',
            f'HIDDEN {ident} PARENT {root if ident != grandchild else hidden}',
        )
    check_hidden_results(bob)
    header, title, body = inspect(admin, grandchild)
    assert b'HIDDEN 1' in header and body == b'grand-body-secret\r\n'


def check_deep_thread(admin, bob):
    # Deep topology exercises iterative visibility and invalidation on restore.
    first = post(bob, 'deep-root', 'deep-body')
    parent = first
    for _ in range(128):
        parent = post(bob, 'deep-child', 'deep-body', parent)
    expect(admin, f'HIDE {first}', f'HIDDEN SAVED {first}')
    expect(bob, f'READ {parent}', f'HIDDEN {parent} PARENT {parent - 1}')
    expect(admin, f'RESTORE {first}', f'RESTORED {first}')
    assert read(bob, parent)[2] == 'deep-body\r\n'
    return parent


def check_visibility(binary, directory):
    server = Server(
        binary, directory / 'notes', members=directory / 'members', admins=directory / 'admins'
    )
    admin, bob = Client(server.port), Client(server.port)
    try:
        auth(admin, 'admin')
        auth(bob, 'bob', True)
        root, hidden, grandchild, sibling = post_thread(bob)
        check_hidden_branch(admin, bob, root, hidden, grandchild, sibling)
        check_withdrawal(admin, bob, root, hidden, grandchild, sibling)
        parent = check_deep_thread(admin, bob)
        print(
            'PASS ordinary-board withdrawal/hide cascade, visible counts/navigation, audit and deep topology'
        )
    finally:
        admin.close()
        bob.close()
        server.close()
    return parent


def check_restored_copy(binary, copy, parent):
    server = Server(binary, copy / 'notes', members=copy / 'members', admins=copy / 'admins')
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        expect(admin, 'READ 1', 'WITHDRAWN 1 PARENT 0')
        expect(admin, 'RESTORE 3', 'RESTORED 3')
        expect(admin, 'READ 3', 'HIDDEN 3 PARENT 2')
        assert inspect(admin, 3)[2] == b'grand-body-secret\r\n'
        assert post(admin, 'after reclaim', 'retained ids') == parent + 1
        _, history, _ = page(admin, 'AUDIT ARTICLE 1')
        assert any(b'WITHDRAW' in line for line in history), history
    finally:
        admin.close()
        server.close()


def check_reclamation(binary, directory, parent):
    # Reclaim only the withdrawn parent's body in a separate restored copy.
    # Descendant data and audit survive; restoring a child cannot republish it.
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
    import maintenance

    original = hashlib.sha256((directory / 'notes').read_bytes()).digest()
    with tempfile.TemporaryDirectory() as maintenance_tmp:
        dest = Path(maintenance_tmp)
        archive = dest / 'backup.tar.gz'
        copy = dest / 'copy'
        maintenance.backup(directory, 'notes', 'members', archive)
        maintenance.restore(archive, copy, compact=True, reclaim_withdrawn=True)
        assert hashlib.sha256((directory / 'notes').read_bytes()).digest() == original
        assert b'root-body-secret' not in (copy / 'notes').read_bytes()
        assert b'grand-body-secret' in (copy / 'notes').read_bytes()
        check_restored_copy(binary, copy, parent)


def run(binary):
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        register_admin(binary, directory)
        parent = check_visibility(binary, directory)
        check_reclamation(binary, directory, parent)
        print('PASS withdrawn-body reclamation preserves descendants, audit and monotonic IDs')


if __name__ == '__main__':
    run(str(Path(sys.argv[1]).resolve()))
