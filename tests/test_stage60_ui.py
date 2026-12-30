"""Case-aware Telnet UI, preserved content/secrets, board management and admin idle."""

import pathlib
import sys
import tempfile
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd
from test_telnet import Client as Telnet

ROOT = pathlib.Path(__file__).resolve().parents[1]


def register_members(binary, board, users, admins):
    server = Server(binary, board, members=users)
    for name in ('admin', 'alice'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()
    admins.write_text('1\n')


def check_guest_cutoff(server):
    guest = Client(server.port)
    guest.sock.settimeout(5)
    try:
        assert guest.line() == b'BYE idle timeout'
    finally:
        guest.close()


def check_member_cutoff(server):
    alice = Client(server.port)
    auth(alice, 'alice')
    alice.sock.settimeout(5)
    try:
        assert alice.line() == b'BYE idle timeout'
    finally:
        alice.close()


def check_idle_policy(binary, board, server_options):
    server = Server(binary, board, **server_options, options=['--idle-seconds', '2'])
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        time.sleep(3)
        assert cmd(admin, 'ping') == b'PONG'
        check_guest_cutoff(server)
        check_member_cutoff(server)
        assert cmd(admin, 'PING') == b'PONG'
    finally:
        admin.close()
        server.close()


def login_and_select_language(admin, alice):
    banner = admin.until()
    alice.until()
    assert b'Bulletin Board System' in banner
    admin.cmd('login admin', b'> ')
    admin.cmd(PASSWORD)
    alice.cmd('login alice', b'> ')
    alice.cmd(PASSWORD)
    result = alice.cmd('lang EN')
    assert b'LANG EN' in result and b'Display language: en' in result
    assert '表示言語'.encode() in alice.cmd('lang JA')
    alice.cmd('lang EN')
    admin.cmd('lang EN')
    assert b'PAGER OFF' in alice.cmd('pager off')


def check_case_preservation(alice):
    result = alice.cmd('post Mixed Title', b'Body > ')
    assert b'POST Mixed Title' in result and b'MIXED TITLE' not in result
    result = alice.cmd('Mixed Body stays Lower', b'Body > ')
    assert b'Mixed Body stays Lower' in result
    result = alice.cmd('/preview', b'Body > ')
    assert b'Mixed Body stays Lower' in result
    result = alice.cmd('/cancel')
    assert b'cancelled' in result


def check_buffer_import(alice):
    alice.cmd('post Imported Title', b'Body > ')
    alice.cmd('Original Body', b'Body > ')
    result = alice.cmd('.')
    import re

    ident = int(re.search(rb'Saved article #(\d+)', result)[1])
    alice.cmd(f'read {ident}')
    assert b'shared edit buffer' in alice.cmd('g')
    alice.cmd('BUFFER', b'Body > ')
    assert b'Original Body' in alice.cmd('/preview', b'Body > ')
    alice.cmd('/cancel')


def prepare_child_guide(admin, alice):
    admin.cmd('boardset 2|1|all|member|Child|short')
    assert b'password updated' in admin.cmd('boardpass 2 none confirm')
    admin.cmd('infoedit 2', b'Body > ')
    for i in range(12):
        admin.cmd('Guide line ' + str(i), b'Body > ')
    assert b'information saved' in admin.cmd('/save')
    result = alice.cmd('info 2')
    assert b'Guide line 11' in result, result


def check_board_password(admin, alice):
    time.sleep(1.05)
    admin.cmd('boardpass 2', b'> ')
    secret = 'CaseSensitiveBoardPass'
    assert secret.encode() not in admin.cmd(secret, b'> ')
    assert secret.encode() not in admin.cmd(secret)
    assert b'board password' in alice.cmd('board 2', b'> ')
    assert secret.encode() not in alice.cmd(secret)
    assert b'Guide line 11' in alice.cmd('INFO')
    return secret


def check_pager_revocation(admin, alice, secret):
    alice.cmd('pager on')
    alice.cmd('pager size 80 8')
    result = alice.cmd('info 2', b'[Enter/Q/OFF]> ')
    assert b'Guide line 11' not in result
    time.sleep(1.05)
    admin.cmd('boardpass 2', b'> ')
    admin.cmd(secret + 'new', b'> ')
    admin.cmd(secret + 'new')
    assert b'Guide line 11' not in alice.cmd(
        ''
    )  # revoked pager cannot serve buffered content
    alice.cmd('pager off')


def check_raw_board_options(admin):
    assert b'Board #2 article access' in admin.cmd('boardaccess 2')
    admin.cmd('boardoptions 2 MENU 0 0 0 2')
    assert b'write=no' in admin.cmd('RAW', b'RAW\r\n') + admin.cmd('BOARDS', b'END NEXT 0\r\n')


def check_telnet_session(binary, board, server_options, lang):
    server = Server(
        binary,
        board,
        **server_options,
        menu=True,
        telnet=True,
        language=lang,
        menu_dir=ROOT / 'menus',
        options=['--banner', str(ROOT / 'banner.txt')],
    )
    admin = Telnet(server.port)
    alice = Telnet(server.port)
    try:
        login_and_select_language(admin, alice)
        check_case_preservation(alice)
        check_buffer_import(alice)
        prepare_child_guide(admin, alice)
        secret = check_board_password(admin, alice)
        check_pager_revocation(admin, alice, secret)
        check_raw_board_options(admin)
    finally:
        admin.close()
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='stage60-ui-') as d:
        directory = pathlib.Path(d)
        board = directory / 'notes'
        users = directory / 'users'
        admins = directory / 'admins'
        register_members(binary, board, users, admins)
        server_options = dict(members=users, admins=admins)
        check_idle_policy(binary, board, server_options)
        for lang in ('en', 'ja'):
            check_telnet_session(binary, board, server_options, lang)
    print(
        'PASS stage60 UI: global admin idle exemption, guest/member cutoff, uppercase command echo, case-sensitive content/passwords, JA/EN, lowercase editor commands, G import and long INFO'
    )


if __name__ == '__main__':
    run(sys.argv[1])
