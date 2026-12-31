"""Stage61 profiles, group100, shared editor buffer, vault and session settings."""

import pathlib
import sys
import tempfile
import subprocess
from test_board import Server, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def prepare_vault(ctl, vault_path, directory):
    subprocess.run([ctl, 'init', str(vault_path)], check=True, capture_output=True)
    source = directory / 'test.txt'
    source.write_text('Hello mixed CASE\nSecond line\n', encoding='utf-8')
    subprocess.run(
        [ctl, 'import', str(vault_path), str(source), 'HELLO.TXT', 'guide'],
        check=True,
        capture_output=True,
    )


def register_members(binary, board, members_path, vault_path, admins):
    server = Server(binary, board, members=members_path, vault=vault_path)
    for name in ('admin', 'alice', 'bob'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()
    admins.write_text('1\n')


def check_field_shorthand(alice):
    for field in (
        'HANDLE',
        'BIO',
        'LOCATION',
        'OCCUPATION',
        'INTERESTS',
        'WEBSITE',
        'CONTACT',
    ):
        assert cmd(alice, field + ' Short value') == b'PROFILE SAVED'
        assert (field + ' Short value').encode() in rows(alice, 'PROFILE', b'END PROFILE')
        assert cmd(alice, field) == b'PROFILE SAVED'  # preserve empty/clear shorthand


def check_member_visibility(alice, bob, admin):
    for field, value in [
        ('MACHINE', 'PC-98'),
        ('BIRTHDAY', '1968-02-29'),
        ('REALNAME', 'Private Name'),
        ('PHONE', '555-0100'),
    ]:
        assert cmd(alice, f'profileset {field.lower()} {value}') == b'PROFILE SAVED'
    data = b'\n'.join(rows(bob, 'PROFILEID 2', b'END PROFILE'))
    assert b'Private Name' not in data and b'1968' not in data
    assert b'Private Name' in b'\n'.join(rows(admin, 'PROFILEID 2', b'END PROFILE'))
    assert cmd(alice, 'profilevis birthday monthday') == b'PROFILE SAVED'
    data = b'\n'.join(rows(bob, 'PROFILEID 2', b'END PROFILE'))
    assert b'BIRTHDAY 02-29' in data and b'1968' not in data
    assert not any(x.startswith(b'2 ') for x in rows(bob, 'PROFILEFIND REALNAME Private'))
    assert cmd(alice, 'PROFILEVIS MACHINE MEMBERS') == b'PROFILE SAVED'
    assert any(x.startswith(b'2 ') for x in rows(bob, 'PROFILEFIND MACHINE PC-98'))


def check_profile_validation(members_path, alice, bob, admin):
    journal = pathlib.Path(str(members_path) + '.profile')
    unchanged = journal.stat().st_size
    assert cmd(alice, 'PROFILEVIS HANDLE PRIVATE') == b'ERR profile text'
    assert cmd(alice, 'PROFILEVIS MACHINE MONTHDAY') == b'ERR profile text'
    assert journal.stat().st_size == unchanged
    assert cmd(alice, 'PROFILEVIS MACHINE PRIVATE') == b'PROFILE SAVED'
    assert b'MACHINE PC-98' not in rows(bob, 'PROFILEID 2', b'END PROFILE')
    assert not any(x.startswith(b'2 ') for x in rows(bob, 'PROFILEFIND MACHINE PC-98'))
    assert b'MACHINE PC-98' in rows(alice, 'PROFILE', b'END PROFILE')
    assert b'MACHINE PC-98' in rows(admin, 'PROFILEID 2', b'END PROFILE')
    unchanged = journal.stat().st_size
    assert cmd(alice, 'PROFILESET BIRTHDAY 1900-02-29') == b'ERR profile text'
    assert cmd(alice, 'PROFILESET BIRTHDAY 1968X02-29') == b'ERR profile text'
    assert journal.stat().st_size == unchanged
    assert b'BIRTHDAY 1968-02-29' in rows(alice, 'PROFILE', b'END PROFILE')


def check_shared_buffer(alice, bob):
    assert cmd(alice, 'BIOEDIT') == b'DOCUMENT EDIT'
    for i in range(20):
        alice.send(('Line Mixed ' + str(i) + ' x' * 30 + '\n').encode())
    assert cmd(alice, '/save') == b'PROFILE SAVED'
    assert b'Line Mixed 19' in b'\n'.join(rows(bob, 'PROFILEID 2', b'END PROFILE'))
    assert cmd(alice, 'BUFFER') == b'DOCUMENT EDIT'
    alice.send(b'Shared Mixed\n')
    assert cmd(alice, '/save') == b'PROFILE SAVED'
    assert cmd(alice, 'POST Buffer article').startswith(b'EDIT')
    assert cmd(alice, '/buffer') == b'BUFFER IMPORTED'
    assert cmd(alice, '.').startswith(b'SAVED')
    assert read(alice, 1)[2] == 'Shared Mixed\r\n'


def assign_group_after_settings(alice, admin):
    assert cmd(alice, 'EDITOR LINE')  # localized editor response
    assert cmd(alice, 'PAGER SIZE 100 35') == b'PAGER SIZE SET'
    assert cmd(alice, 'PREFS SAVE').startswith(b'PREFS SAVED')
    assert cmd(admin, 'GROUP 2 100').startswith(b'RIGHTS 2')


def check_group_board(admin, alice, bob):
    assert any(x.startswith(b'2 ') for x in rows(admin, 'PROFILEFIND GROUP 100'))
    assert cmd(admin, 'BOARDSET 2|1|g100|g100|Group100|test') == b'BOARD UPDATED 2'
    assert cmd(alice, 'BOARD 2').startswith(b'BOARD 2')
    assert cmd(bob, 'BOARD 2') == b'ERR board unavailable'


def check_vault_ownership(admin, alice, bob):
    assert cmd(admin, 'FILEBOARDSET -|member|member') == b'FILEBOARD UPDATED'
    assert cmd(admin, 'FILEBOARDSIGOP -|2') == b'FILEBOARD UPDATED'
    assert cmd(alice, 'FILEOWNER 1 3') == b'FILE OWNER CHANGED 1'
    assert cmd(bob, 'FILEOWNER 1 2') == b'ERR vault denied'
    assert cmd(bob, 'FILEASCII 1 ON') == b'FILE ATTRIBUTE CHANGED 1'
    assert b'Hello mixed CASE' in b'\n'.join(rows(bob, 'FILETYPE 1', b'END TEXT'))
    assert any(x.startswith(b'FILEITEM 1 ') for x in rows(bob, 'FILESEARCH *.txt'))
    assert not any(x.startswith(b'FILEITEM ') for x in rows(bob, 'FILESEARCH *.lzh'))


def check_vault_guide(alice, bob):
    assert cmd(alice, 'FILEBOARDNAME -|Public files') == b'FILEBOARD UPDATED'
    assert b'/SAVE' in cmd(alice, 'FILEINFOEDIT -')
    cmd(alice, '/EDITOR BETA')
    alice.send(b'Long vault guide\n')
    assert cmd(alice, '/save') == b'FILEBOARD UPDATED'
    info = b'\n'.join(rows(bob, 'FILEBOARDINFO -', b'END FILEBOARD'))
    assert b'Public files' in info and b'Long vault guide' in info


def check_member_services(binary, board, members_path, server_options):
    server = Server(binary, board, **server_options)
    admin, alice, bob = [Client(server.port) for _ in range(3)]
    try:
        auth(admin, 'admin')
        auth(alice, 'alice')
        auth(bob, 'bob')
        check_field_shorthand(alice)
        check_member_visibility(alice, bob, admin)
        check_profile_validation(members_path, alice, bob, admin)
        check_shared_buffer(alice, bob)
        assign_group_after_settings(alice, admin)
        alice.close()
        alice = Client(server.port)
        auth(alice, 'alice')
        check_group_board(admin, alice, bob)
        check_vault_ownership(admin, alice, bob)
        check_vault_guide(alice, bob)
    finally:
        admin.close()
        alice.close()
        bob.close()
        server.close()


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='stage61-') as d:
        directory = pathlib.Path(d)
        board = directory / 'notes'
        members_path = directory / 'members'
        vault_path = directory / 'vault'
        admins = directory / 'admins'
        prepare_vault(ctl, vault_path, directory)
        register_members(binary, board, members_path, vault_path, admins)
        server_options = dict(members=members_path, admins=admins, vault=vault_path)
        check_member_services(binary, board, members_path, server_options)


if __name__ == '__main__':
    run(*sys.argv[1:])
    print('stage61 profiles/vault: PASS')
