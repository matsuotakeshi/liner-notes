"""Vault mutation services through real identities, worker ACLs and both stores."""

from contextlib import closing, ExitStack
from pathlib import Path
import hashlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd, receive, counts
from test_vault_query_core import expect, rows, pages

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector


def password(client, path, secret):
    expect(client, 'FILEBOARDPASS ' + path, b'NEW PASSWORD')
    expect(client, secret, b'CONFIRM PASSWORD')
    expect(client, secret, b'FILEBOARD UPDATED')


def seed_vault(ctl, root, vault):
    source = root / 'source'
    payload = b'preserved payload\n'
    source.write_bytes(payload)
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    for n in (1, 2):
        subprocess.run(
            [ctl, 'import', str(vault), str(source), f'file{n}.txt', 'original'],
            check=True,
            capture_output=True,
        )
    return payload


def register_members(start, admins):
    with closing(start()) as server:
        for name in ('admin', 'sigop', 'owner', 'reader'):
            with closing(Client(server.port)) as member:
                auth(member, name, True)
    admins.write_text('1\n', encoding='ascii')


def configure_access(admin):
    for path in ('-', 'parent', 'parent/child', 'parent/target', 'other'):
        expect(admin, f'FILEBOARDSET {path}|member|member', b'FILEBOARD UPDATED')
    expect(admin, 'FILECATEGORY 1 parent/child', b'FILE CATEGORY 1')
    expect(admin, 'FILECATEGORY 2 other', b'FILE CATEGORY 2')
    expect(admin, 'FILEOWNER 1 3', b'FILE OWNER CHANGED 1')
    expect(admin, 'FILEBOARDSIGOP parent|2', b'FILEBOARD UPDATED')


def check_owner_and_reader(owner, reader):
    expect(owner, 'FILEDESC 1 owner description', b'FILE EDITED 1')
    expect(owner, 'FILEASCII 1 ON', b'FILE ATTRIBUTE CHANGED 1')
    for command in (
        'FILERENAME 1 forbidden',
        'FILEOWNER 1 4',
        'FILEHIDE 1 CONFIRM',
        'FILERESTORE 1 CONFIRM',
        'FILECOPY 1 parent/target',
    ):
        expect(owner, command, b'ERR vault denied')
    expect(reader, 'FILEDESC 1 forbidden', b'ERR vault denied')
    expect(reader, 'FILEDELETE 1 CONFIRM', b'ERR vault denied')


def check_delegated_copy(sigop, owner, vault, payload):
    expect(sigop, 'FILERENAME 1 ../escape', b'ERR vault syntax')
    expect(sigop, 'FILERENAME 1 renamed.txt', b'FILE RENAMED 1')
    expect(sigop, 'FILECOPY 1 other', b'ERR vault denied')
    expect(sigop, 'FILECOPY 2 parent/target', b'ERR vault denied')
    expect(sigop, 'FILECOPY 1 parent/target', b'FILE COPIED 1 3')
    detail = rows(owner, 'FILE 3', b'END FILE')
    assert all(
        row in detail
        for row in (
            b'NAME renamed.txt',
            b'DESCRIPTION owner description',
            b'PUBLISHER legacy-member:3',
            b'CATEGORY parent/target',
            b'ASCII ON',
            b'PROTOCOL COPY',
        )
    ), detail
    assert (vault / '00000003.bin').read_bytes() == payload


def check_hide_and_reclaim(sigop, reader, owner, admin, vault, payload):
    expect(sigop, 'FILECATEGORY 3 other', b'ERR vault denied')
    expect(sigop, 'FILECATEGORY 3 parent/child', b'FILE CATEGORY 3')
    expect(sigop, 'FILEHIDE 1 CONFIRM', b'FILE HIDDEN 1')
    expect(reader, 'FILE 1', b'ERR no file')
    expect(sigop, 'FILERESTORE 1 CONFIRM', b'FILE RESTORED 1')
    assert b'NAME renamed.txt' in rows(reader, 'FILE 1', b'END FILE')
    expect(owner, 'FILEDELETE 3 CONFIRM', b'FILE DELETED 3')
    assert not (vault / '00000003.bin').exists()
    expect(admin, 'FILERESTORE 3 CONFIRM', b'ERR no file')
    expect(sigop, 'FILECOPY 1 parent/target', b'FILE COPIED 1 4')
    assert (vault / '00000004.bin').read_bytes() == payload


def check_board_guide(sigop, owner):
    expect(sigop, 'FILEBOARDSET other|none|none', b'ERR vault denied')
    expect(sigop, 'FILEBOARDNAME parent/child|Child title', b'FILEBOARD UPDATED')
    expect(owner, 'FILEINFOEDIT parent/child', b'ERR vault denied')
    assert b'/SAVE' in cmd(sigop, 'FILEINFOEDIT parent/child')
    cmd(sigop, '/EDITOR BETA')
    sigop.send(b'First guide line\nSecond guide line\n')
    expect(sigop, '/save', b'FILEBOARD UPDATED')
    info = b'\n'.join(rows(owner, 'FILEBOARDINFO parent/child', b'END FILEBOARD'))
    assert b'Child title' in info and b'First guide line' in info and b'Second guide line' in info


def check_retained_history(client):
    assert counts(client) == 2
    assert sum(row.startswith(b'DOWNLOADROW ') for row in rows(client, 'FILEHISTORY 1')) == 1


def check_download_retention(server, sigop, admin):
    with closing(LineConnector('127.0.0.1', server.port, 'reader', PASSWORD)) as api:
        for _ in range(2):
            receive(api, 1)
            api.complete_download(1)
    expect(sigop, 'FILEBOARDOPTIONS parent/child|BOARD 2 1', b'FILEBOARD UPDATED')
    check_retained_history(admin)
    expect(sigop, 'FILEBOARDOPTIONS parent/child|MENU 2 1', b'ERR vault syntax')


def check_parent_password(admin, owner):
    password(admin, 'parent', 'Vault-password-1')
    expect(owner, 'FILE 1', b'ERR no file')
    expect(owner, 'FILEUNLOCK parent', b'PASSWORD')
    expect(owner, 'wrong-password', b'ERR vault denied')
    expect(owner, 'FILEUNLOCK parent', b'PASSWORD')
    assert cmd(owner, 'Vault-password-1').startswith(b'FILEBOARD UNLOCKED ')
    assert b'NAME renamed.txt' in rows(owner, 'FILE 1', b'END FILE')
    password(admin, 'parent', 'Vault-password-2')
    expect(owner, 'FILE 1', b'ERR no file')
    expect(admin, 'FILEBOARDPASS parent NONE CONFIRM', b'FILEBOARD UPDATED')


def check_revocation_and_audit(sigop, admin, reader, owner, vault, payload):
    # Parent delegation, then live revocation: no cached management grant.
    expect(sigop, 'FILEBOARDSIGOP parent/child|4', b'FILEBOARD UPDATED')
    expect(admin, 'FILEBOARDSIGOP parent|NONE', b'FILEBOARD UPDATED')
    expect(sigop, 'FILERENAME 1 forbidden', b'ERR vault denied')
    expect(sigop, 'FILEINFOEDIT parent/child', b'ERR vault denied')
    expect(reader, 'FILERENAME 1 final.txt', b'FILE RENAMED 1')
    expect(owner, 'FILEDESC 1 final description', b'FILE EDITED 1')
    expect(reader, 'FILEAUDIT', b'ERR vault denied')
    audit = pages(admin, 'FILEAUDIT', 'FILEAUDIT {}')
    assert any(b' N\t' in row for row in audit if row.startswith(b'VEVENT ')), audit
    assert (
        hashlib.sha256((vault / '00000001.bin').read_bytes()).digest()
        == hashlib.sha256(payload).digest()
    )


def check_management(start, vault, payload):
    with closing(start()) as server, ExitStack() as stack:
        admin, sigop, owner, reader, guest = [
            stack.enter_context(closing(Client(server.port))) for _ in range(5)
        ]
        for client, name in (
            (admin, 'admin'),
            (sigop, 'sigop'),
            (owner, 'owner'),
            (reader, 'reader'),
        ):
            auth(client, name)
        expect(guest, 'FILEDESC 1 forbidden', b'ERR login required')
        configure_access(admin)
        check_owner_and_reader(owner, reader)
        check_delegated_copy(sigop, owner, vault, payload)
        check_hide_and_reclaim(sigop, reader, owner, admin, vault, payload)
        check_board_guide(sigop, owner)
        check_download_retention(server, sigop, admin)
        check_parent_password(admin, owner)
        check_revocation_and_audit(sigop, admin, reader, owner, vault, payload)


def check_restarted_state(admin, owner):
    auth(admin, 'admin')
    auth(owner, 'owner')
    detail = rows(owner, 'FILE 1', b'END FILE')
    assert b'NAME final.txt' in detail and b'DESCRIPTION final description' in detail
    expect(owner, 'FILE 3', b'ERR no file')
    check_retained_history(admin)
    assert b'PROTOCOL COPY' in rows(owner, 'FILE 4', b'END FILE')


def run(binary, ctl, sqlite):
    with tempfile.TemporaryDirectory(prefix='vault-management-') as directory:
        root = Path(directory)
        vault, admins = root / 'vault', root / 'admins'
        payload = seed_vault(ctl, root, vault)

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
        check_management(start, vault, payload)
        with (
            closing(start()) as server,
            closing(Client(server.port)) as admin,
            closing(Client(server.port)) as owner,
        ):
            check_restarted_state(admin, owner)
    print(
        'PASS: vault management, owner/inherited SIGOP/revocation, copy/reclaim, guide/password, retention/restart; '
        + ('SQLite' if sqlite else 'journals')
    )


if __name__ == '__main__':
    binary, ctl = (str(Path(arg).resolve()) for arg in sys.argv[1:3])
    for sqlite in (False, True):
        run(binary, ctl, sqlite)
