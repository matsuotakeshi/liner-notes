"""Restart/privacy boundaries, transaction truncation, group migration and editor isolation."""

import pathlib
import sys
import tempfile
import subprocess
import os
import signal
from test_board import Server, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_ui import Menu
from test_stage58 import cmd, rows
from chat_fixture import join, until


def prepare_text_file(ctl, vault_dir, work_dir):
    subprocess.run([ctl, 'init', str(vault_dir)], check=True, capture_output=True)
    # UTF-8 straddles vault read chunks. Terminal controls must never reach the UI.
    payload = b'A' * 767 + 'あいう'.encode() + b'\x1b[2J\xc2\x9b31m\n' + b'Z' * 7000
    source = work_dir / 'text'
    source.write_bytes(payload)
    subprocess.run(
        [ctl, 'import', str(vault_dir), str(source), 'UTF8.TXT', 'text'],
        check=True,
        capture_output=True,
    )


def register_members(binary, board, member_path, vault_dir):
    server = Server(binary, board, members=member_path, vault=vault_dir)
    for name in ('admin', 'alice', 'bob'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()


def check_profile_limit(client):
    assert cmd(client, 'PROFILESET REALNAME Secret Name') == b'PROFILE SAVED'
    assert cmd(client, 'PROFILEVIS HANDLE PRIVATE') == b'ERR profile text'
    assert cmd(client, 'PROFILEVIS BIO PRIVATE') == b'PROFILE SAVED'
    assert cmd(client, 'BIOEDIT') == b'DOCUMENT EDIT'
    for _ in range(4):
        client.send(b'x' * 2046 + b'\r\n')
    assert cmd(client, '.') == b'PROFILE SAVED'  # exactly 8192 bytes
    assert cmd(client, 'BIOEDIT') == b'DOCUMENT EDIT'
    client.send(b'overflow\n')
    assert cmd(client, '.') == b'ERR profile text'
    assert cmd(client, '/cancel') == b'CANCELLED'


def check_editor_isolation(client, bob):
    assert cmd(client, 'BUFFER') == b'DOCUMENT EDIT'
    client.send(b'Common Mixed Case\n')
    assert cmd(client, '/save') == b'PROFILE SAVED'
    assert cmd(client, 'POST editor-isolation').startswith(b'EDIT')
    client.send(b'Original Mixed Case\n')
    client.send(b'/online\n')
    until(client, b'CHAT END')
    client.send(('/talk ' + bob.greeting.split()[1].decode() + '\n').encode())
    until(client, b'CHAT TALK OPEN ')
    client.send(b'PrivateMessage\n')
    until(client, b'CHAT PRIVATE TO ')
    until(bob, b'CHAT PRIVATE FROM ')
    assert cmd(client, '//') == b'TALK CLOSED'
    assert cmd(client, '/buffer') == b'BUFFER IMPORTED'
    assert cmd(client, '/undo').startswith(b'DRAFT')
    assert cmd(client, '.').startswith(b'SAVED')
    assert read(client, 1)[2] == 'Original Mixed Case\r\n'


def check_chat_call(client, admin):
    join(client)
    client.send(b'#\n')
    until(client, b'END USERSTATS')
    client.send(b'\\\nLunch Mixed\n')
    assert client.line().endswith(b'MEMO SAVED')
    client.send(b'd\n')
    until(client, b'CALL DELIVERED 1')
    until(admin, b'CHAT SYSOP CALL')
    client.send(b'//\n')
    until(client, b'CHAT CLOSED')


def check_group_denials(admin, client, bob, member_path):
    unchanged = member_path.stat().st_size
    assert cmd(client, 'GROUPMOVE 100 99 CONFIRM') == b'ERR admin required'
    assert cmd(admin, 'GROUPMOVE 100 100 CONFIRM') == b'ERR rights syntax'
    assert member_path.stat().st_size == unchanged
    assert cmd(bob, 'RIGHTS').startswith(b'RIGHTS 3 ')  # denied requests do not revoke peers
    assert cmd(admin, 'GROUP 2 100').startswith(b'RIGHTS')


def check_group_revocation(server, admin, bob, member_path):
    duplicate = Client(server.port)
    try:
        auth(duplicate, 'admin')
        assert cmd(admin, 'GROUPMOVE 100 99 CONFIRM') == b'GROUP MOVED'
        assert bob.line() == b'ERR session revoked'  # even a member outside the source group
        assert duplicate.line() == b'ERR session revoked'  # only the issuing connection survives
        assert cmd(admin, 'RIGHTS').startswith(b'RIGHTS 1 ')
        unchanged = member_path.stat().st_size
        assert (
            cmd(admin, 'GROUPMOVE 100 99 CONFIRM') == b'GROUP MOVED'
        )  # empty source still commits
        assert member_path.stat().st_size > unchanged
        assert cmd(admin, 'RIGHTS').startswith(b'RIGHTS 1 ')
    finally:
        duplicate.close()


def check_file_permissions_and_text(client, admin):
    assert b'GROUPS 99 ' in cmd(client, 'RIGHTS')
    assert cmd(admin, 'FILEBOARDSET -|member|member') == b'FILEBOARD UPDATED'
    assert cmd(admin, 'FILEBOARDSIGOP -|2') == b'FILEBOARD UPDATED'
    assert cmd(client, 'FILEOWNER 1 2') == b'FILE OWNER CHANGED 1'
    assert cmd(client, 'FILEASCII 1 ON') == b'FILE ATTRIBUTE CHANGED 1'
    result = rows(client, 'FILETYPE 1', b'END TEXT')
    body = b'\n'.join(result)
    assert 'あいう'.encode() in body and b'\x1b' not in body and b'\xc2\x9b' not in body
    offset = int(result[-1].split()[-1])
    assert offset > 0
    assert rows(client, 'FILETYPE 1 ' + str(offset), b'END TEXT')[-1] == b'END TEXT NEXT 0'
    assert cmd(admin, 'FILEBOARDSIGOP -|NONE') == b'FILEBOARD UPDATED'
    assert cmd(client, 'FILEOWNER 1 3') == b'ERR vault denied'


def save_editor_preferences(client):
    assert cmd(client, 'EDITOR LINE')
    assert cmd(client, 'PAGER SIZE 110 11') == b'PAGER SIZE SET'
    assert cmd(client, 'PREFS SAVE').startswith(b'PREFS SAVED')


def assign_all_groups(admin):
    for group in range(1, 101):
        assert cmd(admin, f'GROUP 3 {group}').startswith(b'RIGHTS 3 ')
    all_groups = ','.join(map(str, range(1, 101)))
    assert all_groups.encode() in cmd(admin, 'RIGHTS 3')
    return all_groups


def check_profile_privacy(client, bob):
    assert b'Secret Name' in b'\n'.join(rows(client, 'PROFILEID 2', b'END PROFILE'))
    visible = b'\n'.join(rows(bob, 'PROFILEID 2', b'END PROFILE'))
    assert b'Secret Name' not in visible and b'xxx' not in visible
    assert not any(x.startswith(b'2 ') for x in rows(bob, 'PROFILEFIND REALNAME Secret'))
    assert b'GROUPS 99 ' in cmd(client, 'RIGHTS')


def check_restored_editor(client):
    assert cmd(client, 'POST restored').startswith(b'EDIT')
    client.send(b'A\n')  # restored line editor command
    assert cmd(client, 'Persisted line mode') == b'DRAFT LINE INSERTED'
    client.send(b'//\n')  # return from input
    assert cmd(client, '.').startswith(b'SAVED')
    assert read(client, 2)[2] == 'Persisted line mode\r\n'
    assert cmd(client, 'BUFFER') == b'DOCUMENT EDIT'
    assert cmd(client, '/EDITOR BETA')
    assert cmd(client, '/save') == b'PROFILE SAVED'


def check_restored_settings(binary, board, server_options):
    server = Server(binary, board, **server_options)
    client, bob = Client(server.port), Client(server.port)
    try:
        auth(client, 'alice')
        auth(bob, 'bob')
        check_profile_privacy(client, bob)
        check_restored_editor(client)
    finally:
        client.close()
        bob.close()
        server.close()


def check_menu_text(binary, board, server_options, all_groups):
    server = Server(binary, board, **server_options, menu=True, language='en')
    client = Menu(server.port)
    try:
        client.until()
        client.cmd('LOGIN bob', '> ')
        client.cmd(PASSWORD)
        client.cmd('LANG EN')
        assert all_groups in client.cmd('RIGHTS')
        text = client.cmd('FILETYPE 1')
        assert 'あいう' in text and 'File 1' in text
        assert 'byte offset' in client.cmd('+')
    finally:
        client.close()
        server.close()


def check_partial_profile_write(saved, resource, binary, board, server_options, profile, rejects):
    limit = len(saved) + 100

    def partial_write():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary, board, **server_options, preexec_fn=partial_write, options=['--user-log', '-']
    )
    client = Client(server.port)
    try:
        auth(client, 'alice')
        assert cmd(client, 'PROFILESET PHONE failure') == b'ERR extras storage'
        assert cmd(client, 'PROFILE') == b'ERR extras storage'
        assert cmd(client, 'PING') == b'PONG'
    finally:
        client.close()
        server.close()
    assert profile.stat().st_size == limit
    rejects()
    profile.write_bytes(saved)


def check_profile_journal(binary, board, member_path, server_options):
    profile = pathlib.Path(str(member_path) + '.profile')
    saved = profile.read_bytes()
    backup = profile.with_suffix('.held')
    profile.rename(backup)

    def rejects():
        r = subprocess.run(
            [binary, '0', str(board), str(member_path)], capture_output=True, timeout=8
        )
        assert r.returncode and b'LISTEN' not in r.stdout, (r.returncode, r.stdout, r.stderr)

    rejects()
    assert not profile.exists()
    backup.rename(profile)
    profile.write_bytes(saved[:-4096])
    rejects()
    profile.write_bytes(saved)
    if os.name == 'posix':
        import fault_io as resource

        check_partial_profile_write(
            saved, resource, binary, board, server_options, profile, rejects
        )


def run(binary, ctl):
    binary, ctl = [str(pathlib.Path(x).resolve()) for x in (binary, ctl)]
    with tempfile.TemporaryDirectory(prefix='stage61-safe-') as directory:
        work_dir = pathlib.Path(directory)
        board = work_dir / 'notes'
        member_path = work_dir / 'members'
        vault_dir = work_dir / 'vault'
        admins = work_dir / 'admins'
        prepare_text_file(ctl, vault_dir, work_dir)
        register_members(binary, board, member_path, vault_dir)
        admins.write_text('1\n')
        server_options = dict(members=member_path, admins=admins, vault=vault_dir)
        server = Server(binary, board, **server_options)
        admin, client, bob = [Client(server.port) for _ in range(3)]
        try:
            auth(admin, 'admin')
            auth(client, 'alice')
            auth(bob, 'bob')
            check_profile_limit(client)
            check_editor_isolation(client, bob)
            check_chat_call(client, admin)
            check_group_denials(admin, client, bob, member_path)
            client.close()
            check_group_revocation(server, admin, bob, member_path)
            bob.close()
            bob = Client(server.port)
            auth(bob, 'bob')
            client = Client(server.port)
            auth(client, 'alice')
            check_file_permissions_and_text(client, admin)
            save_editor_preferences(client)
            bob.close()
            all_groups = assign_all_groups(admin)
        finally:
            admin.close()
            client.close()
            bob.close()
            server.close()
        check_restored_settings(binary, board, server_options)
        check_menu_text(binary, board, server_options, all_groups)
        check_profile_journal(binary, board, member_path, server_options)
    print(
        'PASS stage61 restart/privacy/missing and incomplete journals/group99/editor isolation/UTF8 text'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
