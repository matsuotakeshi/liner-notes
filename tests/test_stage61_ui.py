"""Level limits, admin exemption, public logs, retention, external help and menu order."""

import pathlib
import sys
import tempfile
import time
import shutil
import subprocess
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd, rows
from test_ui import Menu

ROOT = pathlib.Path(__file__).resolve().parents[1]


def register_members(binary, board, members, admins):
    server = Server(binary, board, members=members)
    for name in ('admin', 'alice'):
        member = Client(server.port)
        auth(member, name, True)
        member.close()
    server.close()
    admins.write_text('1\n')


def check_member_timeout(member):
    assert rows(member, 'USERLOG ALL')[0] == b'USERLOG'
    assert rows(member, 'USERTABLE ALL')[0].startswith(b'USERTABLE')
    member.sock.settimeout(7)
    data = b''
    while block := member.sock.recv(8192):
        data += block
    assert '上限'.encode() in data, data


def check_level_limits(binary, board, server_options):
    server = Server(
        binary,
        board,
        **server_options,
        options=[
            '--idle-seconds',
            '0',
            '--level-seconds',
            '2:3',
            '--time-warning',
            '1',
            '--time-grace',
            '1',
            '--userlog-keep',
            '2',
            '--userlog-public',
        ],
    )
    admin, member = Client(server.port), Client(server.port)
    try:
        auth(admin, 'admin')
        auth(member, 'alice')
        check_member_timeout(member)
        assert cmd(admin, 'PING') == b'PONG'
    finally:
        admin.close()
        member.close()
        server.close()


def prepare_help(directory):
    helpdir = directory / 'help'
    shutil.copytree(ROOT / 'help', helpdir)
    for lang in ('en', 'ja'):
        (helpdir / lang / 'profile.txt').write_text(
            'Custom profile help ' + lang + '\n', encoding='utf-8'
        )
    return helpdir


def login_with_banner(admin, guest, lang):
    initial = admin.until()
    guest.until()
    assert 'Bulletin Board System' in initial and '/_____/_/_/' in initial
    admin.cmd('LOGIN admin', '> ')
    admin.cmd(PASSWORD)
    admin.cmd('LANG ' + lang.upper())


def check_menu_order(admin, guest, lang):
    menu = admin.cmd('MENU')
    heading = ' [管理者用]' if lang == 'ja' else ' [Administrator]'
    helpheading = ' [案内・終了]' if lang == 'ja' else ' [Help and exit]'
    assert helpheading in menu and heading in menu, (lang, menu)
    assert (
        menu.index(helpheading)
        < menu.index(heading)
        < menu.index('------------------------------------------------------------')
    ), menu
    assert heading not in guest.cmd('MENU')


def check_help_visibility(admin, guest, lang):
    assert 'Custom profile help ' + lang in admin.cmd('HELP PROFILE')
    assert 'Custom profile help ' + lang in guest.cmd('HELP PROFILE')
    assert 'EDITOR BETA' in admin.cmd('HELP EDITOR')
    result = guest.cmd('HELP ADMIN')
    assert 'Administrator commands' not in result and '管理者の操作' not in result


def check_editor_preference(admin):
    admin.cmd('PAGER SIZE 100 8')
    admin.cmd('EDITOR LINE')
    admin.cmd('PREFS SAVE')
    admin.cmd('LOGOUT')
    time.sleep(1.05)
    admin.cmd('LOGIN admin', '> ')
    admin.cmd(PASSWORD)
    # Raw PREFS file has a versioned UI record and login loaded it; test actual editor next.
    result = admin.cmd('POST saved editor', ending='> ')
    assert 'TEXT EDIT (' in result, result
    admin.cmd('/CANCEL')


def check_menu_session(binary, board, server_options, lang, helpdir):
    server = Server(
        binary,
        board,
        **server_options,
        menu=True,
        language=lang,
        menu_dir=ROOT / 'menus',
        options=['--help-dir', str(helpdir), '--banner', str(ROOT / 'banner.txt')],
    )
    admin, guest = Menu(server.port), Menu(server.port)
    try:
        login_with_banner(admin, guest, lang)
        check_menu_order(admin, guest, lang)
        check_help_visibility(admin, guest, lang)
        check_editor_preference(admin)
    finally:
        admin.close()
        guest.close()
        server.close()


def check_invalid_help(binary, helpdir, board, members):
    custom = helpdir / 'en/profile.txt'
    valid = custom.read_bytes()
    for invalid in (b'', b'\x1b[2J', b'\xc0\x80', b'x' * 16385):
        custom.write_bytes(invalid)
        proc = subprocess.run(
            [binary, '--help-dir', str(helpdir), '0', str(board), str(members)],
            capture_output=True,
            timeout=8,
        )
        assert proc.returncode and b'help:' in proc.stderr and b'LISTEN' not in proc.stdout
    custom.write_bytes(valid)


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='stage61-ui-') as d:
        directory = pathlib.Path(d)
        board = directory / 'notes'
        members = directory / 'members'
        admins = directory / 'admins'
        register_members(binary, board, members, admins)
        server_options = dict(members=members, admins=admins)
        check_level_limits(binary, board, server_options)
        helpdir = prepare_help(directory)
        for lang in ('en', 'ja'):
            check_menu_session(binary, board, server_options, lang, helpdir)
        check_invalid_help(binary, helpdir, board, members)
    print('PASS stage61 level limits/admin exemption/public USERLOG/external HELP/menu and banner')


if __name__ == '__main__':
    run(sys.argv[1])
