"""Vault hierarchy, per-board receipts, password rotation and menu-node isolation."""

from pathlib import Path
import sys
import tempfile
import subprocess
import hashlib
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd, rows, receive, counts

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector, RemoteError


def seed_vault(ctl, vault, root):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    (root / 'tiny').write_bytes(b'abc')
    subprocess.run(
        [ctl, 'import', str(vault), str(root / 'tiny'), 'original.txt', 'original'],
        check=True,
        capture_output=True,
    )


def register_roles(start, admins):
    server = start()
    for login in ('admin', 'sigop', 'reader'):
        client = Client(server.port)
        auth(client, login, True)
        client.close()
    server.close()
    admins.write_text('1\n')


def check_inherited_roles(admin, sigop, reader):
    for path in ('-', 'parent', 'parent/child', 'other', 'menu'):
        assert cmd(admin, 'FILEBOARDSET ' + path + '|member|member') == b'FILEBOARD UPDATED'
    assert cmd(admin, 'FILECATEGORY 1 parent/child') == b'FILE CATEGORY 1'
    assert cmd(admin, 'FILEBOARDSIGOP parent|2') == b'FILEBOARD UPDATED'
    assert cmd(sigop, 'FILERENAME 1 renamed.txt') == b'FILE RENAMED 1'
    assert cmd(reader, 'FILERENAME 1 denied.txt') == b'ERR vault denied'
    assert cmd(sigop, 'FILERENAME 1 ../escape') == b'ERR vault syntax'
    assert cmd(sigop, 'FILEDESC 1 edited') == b'FILE EDITED 1'
    assert cmd(sigop, 'FILEBOARDOPTIONS parent/child|BOARD 2 2') == b'FILEBOARD UPDATED'


def check_receipt_retention(admin, api):
    for _ in range(5):
        receive(api, 1)
        api.complete_download(1)
    assert counts(admin) == 5
    history = rows(admin, 'FILEHISTORY 1')
    assert sum(v.startswith(b'DOWNLOADROW ') for v in history) == 2, history


def check_menu_upload_refused(admin, api):
    assert cmd(admin, 'FILEBOARDOPTIONS menu|MENU 1 0') == b'FILEBOARD UPDATED'
    api.upload_category = 'menu'
    try:
        api.begin(0, hashlib.sha256(b'').hexdigest(), 'denied', '')
    except RemoteError:
        pass
    else:
        raise AssertionError('Menu upload allowed')


def check_parent_password_rotation(admin, sigop, reader, api):
    assert cmd(admin, 'FILEBOARDPASS parent') == b'NEW PASSWORD'
    cmd(admin, 'Password-parent')
    assert cmd(admin, 'Password-parent') == b'FILEBOARD UPDATED'
    try:
        api.info(1)
    except RemoteError:
        pass
    else:
        raise AssertionError('Locked file accessible')
    assert cmd(reader, 'FILEUNLOCK parent') == b'PASSWORD'
    assert cmd(reader, 'Password-parent').startswith(b'FILEBOARD UNLOCKED')
    assert b'NAME renamed.txt' in rows(reader, 'FILE 1', b'END FILE')
    assert cmd(reader, 'LOGOUT') == b'LOGGED OUT'
    time.sleep(1.05)
    auth(reader, 'reader')
    assert cmd(reader, 'FILE 1') == b'ERR no file'
    assert cmd(reader, 'FILEUNLOCK parent') == b'PASSWORD'
    cmd(reader, 'Password-parent')
    assert cmd(admin, 'FILEBOARDPASS parent') == b'NEW PASSWORD'
    cmd(admin, 'Password-changed')
    assert cmd(admin, 'Password-changed') == b'FILEBOARD UPDATED'
    assert cmd(reader, 'FILE 1') == b'ERR no file'
    assert b'NAME renamed.txt' in rows(sigop, 'FILE 1', b'END FILE')


def check_restart_and_delete(start, vault):
    server = start()
    admin = Client(server.port)
    sigop = Client(server.port)
    reader = Client(server.port)
    try:
        auth(admin, 'admin')
        auth(sigop, 'sigop')
        auth(reader, 'reader')
        assert counts(admin) == 5
        assert sum(v.startswith(b'DOWNLOADROW ') for v in rows(admin, 'FILEHISTORY 1')) == 2
        assert cmd(reader, 'FILE 1') == b'ERR no file'
        assert cmd(sigop, 'FILEDELETE 1 CONFIRM') == b'FILE DELETED 1'
        assert not (vault / '00000001.bin').exists()
    finally:
        admin.close()
        sigop.close()
        reader.close()
        server.close()


def run(binary, ctl):
    binary, ctl = [str(Path(v).resolve()) for v in (binary, ctl)]
    with tempfile.TemporaryDirectory(prefix='stage64-vault-') as d:
        root = Path(d)
        board = root / 'notes'
        users = root / 'members'
        admins = root / 'admins'
        vault = root / 'vault'
        seed_vault(ctl, vault, root)

        def start():
            return Server(
                binary,
                board,
                members=users,
                admins=admins if admins.exists() else None,
                vault=vault,
                language='en',
            )

        register_roles(start, admins)
        server = start()
        admin, sigop, reader = [Client(server.port) for _ in range(3)]
        api = None
        try:
            for client, login in zip((admin, sigop, reader), ('admin', 'sigop', 'reader')):
                auth(client, login)
            check_inherited_roles(admin, sigop, reader)
            api = LineConnector('127.0.0.1', server.port, 'reader', PASSWORD)
            check_receipt_retention(admin, api)
            check_menu_upload_refused(admin, api)
            check_parent_password_rotation(admin, sigop, reader, api)
        finally:
            if api:
                api.close()
            for client in (admin, sigop, reader):
                client.close()
            server.close()

        check_restart_and_delete(start, vault)
    print(
        'PASS stage64 inherited vault management, rename, retained receipts and totals, menu nodes, parent password revision/logout/restart, physical deletion'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
