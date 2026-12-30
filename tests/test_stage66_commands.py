"""RTBBS keys over actual Telnet, contextual dispatch and mutation safety."""

from pathlib import Path
import subprocess
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client as Raw
from test_members import auth, PASSWORD
from test_mail import send
from test_telnet import Client


def seed_articles_and_mail(binary, directory):
    server = Server(binary, directory / 'notes', members=directory / 'members', language='en')
    raw = Raw(server.port)
    try:
        auth(raw, 'alice', True)
        post(raw, 'First', 'first body')
        post(raw, 'Second', 'second body')
        post(raw, 'Child', 'child body', 1)
        send(raw, 'alice', 'Mail one', 'mail body')
        raw.close()
        raw = Raw(server.port)
        auth(raw, 'bob', True)
    finally:
        raw.close()
        server.close()


def check_guest_keys(visitor):
    # Main A is registration, M mail, F vault, not the old alias meanings.
    assert b'Username' in visitor.cmd('a', b'> ')
    visitor.cmd('/cancel')
    assert b'Please log in' in visitor.cmd('m')
    assert b'Please log in' in visitor.cmd('f')


def check_main_keys(admin):
    admin.cmd('LOGIN alice', b'> ')
    admin.cmd(PASSWORD)
    assert b'Connections' in admin.cmd('w') or b'alice' in admin.cmd('w')
    out = admin.cmd('l')
    assert b'UTC' in out, out
    assert b'gateway' in admin.cmd('x')
    assert b'Liner notes ' in admin.cmd('v')
    admin.cmd('\\', b'> ')
    admin.cmd('Mixed Case Memo')
    assert b'Mixed Case Memo' in admin.cmd('W')
    assert b'INSTALL' in admin.cmd('i')


def check_profile_and_settings(admin):
    admin.cmd('h', b'> ')
    admin.cmd('Alice Mixed')
    assert b'Alice Mixed' in admin.cmd('PROFILE')
    admin.cmd('1', b'> ')
    admin.cmd('beta')
    admin.cmd('4', b'> ')
    out = admin.cmd('0')
    assert b'OFF' in out, out
    admin.cmd('0')
    assert b'PROFILE' in admin.cmd('p')
    admin.cmd('p', b'> ')
    assert b'Alice Mixed' in admin.cmd('alice')
    admin.cmd('0')


def check_vault_and_chat(admin):
    assert b'Vault' in admin.cmd('f')
    assert b'1' in admin.cmd('b', b'> ')
    admin.cmd('0')
    admin.cmd('i')
    assert b'MAIN ' in admin.cmd('MENU')
    assert b'Gather' in admin.cmd('g', b'Gather > ')
    admin.cmd('/CANCEL')
    admin.cmd('c', b'Chat> ')
    admin.cmd('//')


def check_mail_keys(admin):
    admin.cmd('m', b'0 exit)> ')
    admin.cmd('n', b'> ')
    out = admin.cmd('2000-01-01', b'0 exit)> ')
    assert b'Mail one' in out
    admin.cmd('E', b'> ')
    admin.cmd('alice', b'> ')
    admin.cmd('N', b'Body > ')
    admin.cmd('/CANCEL', b'0 exit)> ')
    admin.cmd('K 1', b'> ')
    admin.cmd('N', b'0 exit)> ')
    assert b'mail body' in admin.cmd('1', b'0 exit)> ')
    assert b'MAIN ' in admin.cmd('MENU')


def check_editor_confirmation(admin):
    admin.cmd('b')
    admin.cmd('1')
    assert b'BOARD' in admin.cmd('?')
    admin.cmd('e', b'> ')
    admin.cmd('New title', b'Body > ')
    admin.cmd('New body', b'Body > ')
    assert b'W: write' in admin.cmd('//', b'> ')
    # No commit before W, and E returns to editing.
    admin.cmd('e', b'Body > ')
    admin.cmd('/PREVIEW', b'Body > ')
    admin.cmd('//', b'> ')
    assert b'Saved article #4' in admin.cmd('w')


def check_read_navigation(admin):
    admin.cmd('0')
    admin.cmd('1')
    assert b'Article #3' in admin.cmd('a')
    assert b'Article #1' in admin.cmd('d')
    assert b'Article #1' in admin.cmd('l')
    admin.cmd('STOP')
    assert b'Article #2' in admin.cmd('')
    admin.cmd('STOP')
    assert b'Article #1' in admin.cmd('p')
    admin.cmd('STOP')


def check_article_changes(admin):
    admin.cmd('k', b'> ')
    admin.cmd('n')
    assert b'first body' in admin.cmd('READ 1')
    admin.cmd('e', b'> ')
    admin.cmd('2', b'> ')
    admin.cmd('Renamed title')
    assert b'Renamed title' in admin.cmd('READ 1')
    admin.cmd('0')
    admin.cmd('f', b'> ')
    assert b'Renamed title' in admin.cmd('alice')
    admin.cmd('n', b'> ')
    assert b'Renamed title' in admin.cmd('2000-01-01')
    admin.cmd('READ 4')
    admin.cmd('k', b'> ')
    assert b'withdraw' in admin.cmd('y').lower()


def check_member_permissions(visitor):
    # Named commands retain their permissions; no privilege supplied by a menu.
    visitor.cmd('LOGIN bob', b'> ')
    visitor.cmd(PASSWORD)
    visitor.cmd('READ 1')
    assert b'administrator' in visitor.cmd('e').lower()
    visitor.cmd('k', b'> ')
    visitor.cmd('y')
    assert b'first body' in visitor.cmd('READ 1')


def check_search_and_language(admin):
    admin.cmd('MENU')
    admin.cmd('SEARCH Renamed')
    assert b'READ ' in admin.cmd('1')
    assert b'Article #1' in admin.cmd('l')
    admin.cmd('STOP')
    admin.cmd('MENU')
    admin.cmd('LANG JA')
    assert '個人設定'.encode() in admin.cmd('?')
    assert b'INSTALL' in admin.cmd('i')
    admin.cmd('h', b'> ')
    admin.cmd('Case Preserved')
    admin.cmd('0')
    admin.cmd('b')
    admin.cmd('1')
    assert '日付'.encode() in admin.cmd('n', b'> ')
    admin.cmd('/cancel')
    admin.cmd('MENU')
    admin.cmd('LANG EN')


def check_telnet_commands(binary, directory, admins):
    server = Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        language='en',
        menu=True,
        telnet=True,
        admins=admins,
        vault=directory / 'vault',
    )
    admin = Client(server.port)
    visitor = Client(server.port)
    try:
        assert b'RTBBS-style' in admin.until()
        visitor.until()
        check_guest_keys(visitor)
        check_main_keys(admin)
        check_profile_and_settings(admin)
        check_vault_and_chat(admin)
        check_mail_keys(admin)
        check_editor_confirmation(admin)
        check_read_navigation(admin)
        check_article_changes(admin)
        check_member_permissions(visitor)
        check_search_and_language(admin)
        admin.cmd('O', b'> ')
        admin.cmd('Y', b'Goodbye')
        assert not admin.sock.recv(1)
    finally:
        admin.close()
        visitor.close()
        server.close()


def check_title_after_restart(binary, directory):
    # Data persisted, including the correctly cancelled destructive action.
    server = Server(binary, directory / 'notes', members=directory / 'members')
    raw = Raw(server.port)
    try:
        auth(raw, 'alice')
        assert read(raw, 1)[1] == 'Renamed title'
    finally:
        raw.close()
        server.close()


def run(binary, vaultctl):
    binary = str(Path(binary).resolve())
    vaultctl = str(Path(vaultctl).resolve())
    with tempfile.TemporaryDirectory(prefix='commands66-') as tmp:
        directory = Path(tmp)
        admins = directory / 'admins'
        admins.write_text('1\n')
        subprocess.run(
            [vaultctl, 'init', str(directory / 'vault')], check=True, capture_output=True
        )
        seed_articles_and_mail(binary, directory)
        check_telnet_commands(binary, directory, admins)
        check_title_after_restart(binary, directory)
    print(
        'PASS stage66: native Telnet RTBBS main/board/read/mail/vault/settings/profile keys, confirmation, authorization, persistence'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
