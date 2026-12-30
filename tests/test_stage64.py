"""Stage64 scope, privacy, SQLite replay and maintenance acceptance tests."""

from pathlib import Path
import sys
import tempfile
import subprocess
import sqlite3
import contextlib
from test_board import Server, post
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd as _cmd, rows

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
import notes_compact


def cmd(c, text):
    result = _cmd(c, text)
    print(repr(result), flush=True)
    return result


def register_members(start, admins):
    server = start()
    for name in ('admin', 'sigop', 'alice', 'bob'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()
    admins.write_text('1\n')


def configure_forums(admin):
    for text in (
        '2|1|member|member|Forum|root',
        '3|2|member|member|Child|leaf',
        '4|1|member|member|Elsewhere|other',
    ):
        assert cmd(admin, 'BOARDSET ' + text).startswith(b'BOARD UPDATED'), text
    assert cmd(admin, 'SIGOP 2 2').startswith(b'SIGOP SET')


def check_group_delegation(admin, sigop, members):
    assert cmd(sigop, 'BOARDOPTIONS 3 BOARD 1 0 0 1000') == b'BOARD OPTIONS SAVED'
    assert cmd(sigop, 'BOARDOPTIONS 4 BOARD 1 0 0 1000') == b'ERR admin required'
    assert cmd(admin, 'BOARDSET 3|2|l2+g10|l2+g10|Child|leaf').startswith(b'BOARD UPDATED')
    assert cmd(sigop, 'BOARD 3').startswith(b'BOARD 3')
    assert cmd(sigop, 'GROUP 3 10').startswith(b'RIGHTS 3')
    assert cmd(admin, 'SIGOPGROUP 3 10') == b'SIGOP GROUP SAVED'
    unchanged = members.stat().st_size
    assert cmd(sigop, 'GROUP 3 10').startswith(b'RIGHTS 3')
    assert members.stat().st_size == unchanged
    assert cmd(sigop, 'UNGROUP 3 10').startswith(b'RIGHTS 3')
    unchanged = members.stat().st_size
    assert cmd(sigop, 'UNGROUP 3 10').startswith(b'RIGHTS 3')
    assert members.stat().st_size == unchanged
    assert cmd(sigop, 'BOARD 4').startswith(b'BOARD 4')
    assert cmd(sigop, 'GROUP 3 10') == b'ERR admin required'
    assert cmd(sigop, 'BOARD 3').startswith(b'BOARD 3')
    assert cmd(sigop, 'GROUP 3 10').startswith(b'RIGHTS 3')


def check_migration_denied(sigop, members):
    assert cmd(sigop, 'GROUP 3 11') == b'ERR admin required'
    assert cmd(sigop, 'GROUP 1 10') == b'ERR admin required'
    assert cmd(sigop, 'UNGROUP 1 10') == b'ERR admin required'
    unchanged = members.stat().st_size
    assert cmd(sigop, 'GROUPMOVE 10 11 CONFIRM') == b'ERR admin required'
    assert (
        members.stat().st_size == unchanged
    )  # delegated membership is not global migration authority


def check_subtree_search(admin, sigop, alice):
    assert cmd(alice, 'BOARD 3').startswith(b'BOARD 3')
    first = post(alice, 'needle alpha', 'private article body')
    assert cmd(admin, 'BOARD 4').startswith(b'BOARD 4')
    other = post(admin, 'needle other', 'other article')
    assert cmd(sigop, 'BOARD 2').startswith(b'BOARD 2')
    found = rows(sigop, 'FIND SUBTREE * needle')
    assert any(line.startswith(str(first).encode() + b' ') for line in found) and not any(
        line.startswith(str(other).encode() + b' ') for line in found
    ), found
    return first


def check_profile_permissions(admin, sigop, alice):
    assert cmd(sigop, 'MEMBERPROFILE 3 MACHINE bad') == b'ERR profile permission or value'
    assert cmd(admin, 'MEMBERPROFILE 3 MACHINE X68000') == b'PROFILE SAVED'
    assert b'MACHINE X68000' in rows(alice, 'PROFILE', b'END PROFILE')


def check_private_mail_import(admin, alice):
    # Private mail import never grants SYSOP a read exception.
    assert cmd(alice, 'MAIL SEND bob sample').startswith(b'MAIL EDIT')
    alice.send(b'private mail text\n')
    assert cmd(alice, '.').startswith(b'MAIL SENT')
    assert cmd(alice, 'MAIL GET 1') == b'MAIL IMPORTED TO BUFFER'
    assert cmd(admin, 'MAIL GET 1') == b'MAIL ERROR unavailable'
    cmd(admin, 'MAIL EXIT')
    cmd(alice, 'MAIL EXIT')


def check_news_checkpoint(alice, board):
    # New checkpoint only advances after the user reaches the end and commits.
    with contextlib.closing(sqlite3.connect(str(board) + '.features.sqlite')) as db:
        assert db.execute('select count(*) from news').fetchone()[0] == 0
    alice.send(b'CHECK ARTICLES\n')
    data = []
    while True:
        line = alice.line()
        data.append(line)
        if line.startswith(b'CHECK NEXT /'):
            break
    assert any(line.startswith(b'NEWS ') for line in data), data
    assert cmd(alice, 'CHECK CANCEL') == b'CHECK CANCELLED'
    alice.send(b'CHECK ARTICLES\n')
    while not alice.line().startswith(b'CHECK NEXT /'):
        pass
    assert cmd(alice, 'CHECK DONE') == b'CHECKPOINT SAVED'
    with contextlib.closing(sqlite3.connect(str(board) + '.features.sqlite')) as db:
        assert db.execute('select count(*) from news where user=3').fetchone()[0] == 1


def configure_vault(admin, sigop):
    # Vault hierarchy, password revision, rename, menu-only node.
    for arg in (
        '-|member|member',
        'files|member|member',
        'files/child|member|member',
        'empty|member|member',
    ):
        assert cmd(admin, 'FILEBOARDSET ' + arg) == b'FILEBOARD UPDATED'
    assert cmd(admin, 'FILEBOARDSIGOP files|2') == b'FILEBOARD UPDATED'
    assert cmd(sigop, 'FILEBOARDNAME files/child|Child') == b'FILEBOARD UPDATED'
    assert cmd(sigop, 'FILEBOARDNAME empty|No') == b'ERR vault denied'
    assert cmd(admin, 'FILEBOARDOPTIONS empty|MENU 1 2') == b'FILEBOARD UPDATED'


def check_vault_password(admin, alice):
    assert cmd(admin, 'FILEBOARDPASS files') == b'NEW PASSWORD'
    assert cmd(admin, 'vault-cancel-64') == b'CONFIRM PASSWORD'
    assert cmd(admin, '/CANCEL') == b'CANCELLED'
    assert cmd(admin, 'FILEBOARDPASS files') == b'NEW PASSWORD'
    assert cmd(admin, 'vault-retry-64') == b'CONFIRM PASSWORD'
    assert cmd(admin, 'vault-cancel-64') == b'ERR password mismatch'
    assert cmd(admin, 'FILEBOARDPASS files') == b'NEW PASSWORD'
    assert cmd(admin, 'vault-secret-64') == b'CONFIRM PASSWORD'
    assert cmd(admin, 'vault-secret-64') == b'FILEBOARD UPDATED'
    assert cmd(alice, 'FILEBOARDINFO files/child') == b'ERR vault denied'
    assert cmd(alice, 'FILEUNLOCK files') == b'PASSWORD'
    assert cmd(alice, 'vault-secret-64').startswith(b'FILEBOARD UNLOCKED')
    assert rows(alice, 'FILEBOARDINFO files/child', b'END FILEBOARD')[0].startswith(
        b'FILEBOARDSETTING'
    )


def exercise_scoped_permissions(start, members, board):
    server = start()
    admin, sigop, alice, bob = [Client(server.port) for _ in range(4)]
    try:
        for client, name in zip((admin, sigop, alice, bob), ('admin', 'sigop', 'alice', 'bob')):
            auth(client, name)
        configure_forums(admin)
        sigop.close()
        sigop = Client(server.port)
        auth(sigop, 'sigop')
        check_group_delegation(admin, sigop, members)
        alice.close()
        alice = Client(server.port)
        auth(alice, 'alice')
        check_migration_denied(sigop, members)
        first = check_subtree_search(admin, sigop, alice)
        check_profile_permissions(admin, sigop, alice)
        check_private_mail_import(admin, alice)
        check_news_checkpoint(alice, board)
        configure_vault(admin, sigop)
        check_vault_password(admin, alice)
        # Delete does not renumber articles; management-tool copy removes the bytes.
        assert cmd(alice, 'BOARD 3').startswith(b'BOARD 3')
        assert cmd(alice, f'WITHDRAW {first} CONFIRM').startswith(b'WITHDRAW SAVED')
    finally:
        for client in (admin, sigop, alice, bob):
            client.close()
        server.close()


def check_reclaimed_copy(directory, board):
    output = directory / 'reclaimed'
    report = notes_compact.compact('board', board, output, True)
    assert (
        report['reclaimed_articles'] == 1 and b'private article body' not in output.read_bytes()
    )
    assert b'private article body' in board.read_bytes()


def check_roles_after_restart(start):
    # Rebuild indexes on restart and retain scoped roles and checkpoint.
    server = start()
    admin = Client(server.port)
    sigop = Client(server.port)
    try:
        auth(admin, 'admin')
        auth(sigop, 'sigop')
        assert cmd(sigop, 'BOARDOPTIONS 3 BOARD 1 0 0 1000') == b'BOARD OPTIONS SAVED'
        assert cmd(admin, 'BOARDGROUP 3 10 11 CONFIRM') == b'BOARD GROUP MOVED'
    finally:
        admin.close()
        sigop.close()
        server.close()


def run(binary, vaultctl):
    binary, vaultctl = map(lambda directory: str(Path(directory).resolve()), (binary, vaultctl))
    with tempfile.TemporaryDirectory(prefix='stage64-') as tmp:
        directory = Path(tmp)
        board = directory / 'notes'
        members = directory / 'members'
        vault = directory / 'vault'
        admins = directory / 'admins'
        subprocess.run([vaultctl, 'init', str(vault)], check=True, capture_output=True)
        (vault / 'limits.conf').write_text('max_files=0\nmax_events=0\nmax_bytes=0\n')

        def start(**extra):
            return Server(
                binary,
                board,
                members=members,
                vault=vault,
                language='en',
                admins=admins if admins.exists() else None,
                **extra,
            )

        register_members(start, admins)
        exercise_scoped_permissions(start, members, board)
        check_reclaimed_copy(directory, board)
        check_roles_after_restart(start)
        print(
            'PASS stage64 inherited/scoped roles, subtree search, private import, checkpoints, vault passwords, profiles, reclaim and replay'
        )


if __name__ == '__main__':
    run(*sys.argv[1:])
