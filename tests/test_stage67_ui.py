"""Telnet reading, prompts, assets, scoped vault listings and permissions."""

from pathlib import Path
import sys
import tempfile
import subprocess
from test_board import Server, post
from test_runtime import Client
from test_telnet import Client as Telnet
from test_members import auth, PASSWORD
from test_mail import send

ROOT = Path(__file__).resolve().parents[1]


def prepare_vault(cli, vault, directory):
    cli('init', vault)
    for path in ('-', 'games', 'games/action', 'games2'):
        cli('board-set', vault, path, 'member', 'member')
    source = directory / 'source'
    source.write_bytes(b'file')
    cli('import-in', vault, 'games/action', source, 'child.zip', 'child scope')
    cli('import-in', vault, 'games2', source, 'outside.zip', 'not in scope')
    cli('import-in', vault, 'games', source, 'readme.txt', 'not a zip')


def seed_messages(binary, board, users):
    server = Server(binary, board, members=users)
    admin, bob = Client(server.port), Client(server.port)
    try:
        auth(admin, 'admin', True)
        auth(bob, 'bob', True)
        post(admin, 'buffer source', 'COMMON BUFFER BODY')
        send(admin, 'bob', 'first mail', 'FIRST MAIL BODY')
        send(admin, 'bob', 'second mail', 'SECOND MAIL BODY')
    finally:
        admin.close()
        bob.close()
        server.close()


def login_members(admin, bob):
    admin.until()
    bob.until()
    admin.cmd('LOGIN admin', b'> ')
    admin.cmd(PASSWORD)
    bob.cmd('LOGIN bob', b'> ')
    bob.cmd(PASSWORD)
    admin.cmd('PAGER OFF')
    bob.cmd('PAGER OFF')


def check_role_menus(admin, bob):
    assert b'SITE INFO 67' in bob.cmd('S')
    version = bob.cmd('V')
    assert b'Liner notes ' in version and b'SITE INFO 67' not in version
    assert b'Administrator' not in bob.cmd('MENU')
    assert b'admin' in bob.cmd('HELP ADMINSTORAGE').lower()
    assert b'1' in admin.cmd('$')
    assert b'db-backup' in admin.cmd('5')
    admin.cmd('MENU')
    bob.cmd('I')
    settings = bob.cmd('D')
    assert b'Asia/Tokyo' in settings and b'ZMODEM' in settings, settings
    bob.cmd('MENU')


def check_article_buffer(bob):
    bob.cmd('READ 1')
    assert b'shared edit buffer' in bob.cmd('G')
    bob.cmd('BUFFER', b'Body > ')
    assert b'COMMON BUFFER BODY' in bob.cmd('/PREVIEW', b'Body > ')
    bob.cmd('/CANCEL')


def check_mail_navigation(bob):
    def mail(command):
        return bob.cmd(command, b'0 exit)> ')

    mail('MAIL')
    assert b'FIRST MAIL BODY' in mail('1')
    assert b'FIRST MAIL BODY' in mail('L')
    assert b'SECOND MAIL BODY' in mail('')
    assert b'FIRST MAIL BODY' in mail('P')
    assert b'buffer' in mail('G').lower()
    assert b'FIRST MAIL BODY' not in mail('MAIL LIST')
    bob.cmd('MAIL EXIT')


def check_scoped_files(bob):
    bob.cmd('VAULT')
    bob.cmd('FILEBOARD games')
    result = bob.cmd('S *.zip')
    assert (
        b'child.zip' in result
        and b'outside.zip' not in result
        and b'readme.txt' not in result
    ), result
    result = bob.cmd('FILENEWS games|2000-01-01')
    assert b'child.zip' in result and b'outside.zip' not in result, result
    assert b'games' in bob.cmd('I')


def check_transfer_prompts(bob):
    assert b'ZMODEM' in bob.cmd('U', b'> ')
    bob.cmd('xmodem', b'> ')
    bob.cmd('description', b'> ')
    bob.cmd('name.txt', b'> ')
    bob.cmd('/CANCEL')
    assert b'1' in bob.cmd('B', b'> ')
    bob.cmd('0')
    bob.cmd('MENU')


def check_logoff(bob):
    assert b'Y' in bob.cmd('O', b'> ')
    assert b'cancel' in bob.cmd('').lower()
    assert b'PONG' in bob.cmd('PING')
    bob.cmd('Q', b'> ')
    result = bob.cmd('Y', b'GOODBYE 67')
    assert b'GOODBYE 67' in result


def check_telnet_services(binary, board, users, admins, vault, options):
    server = Server(
        binary,
        board,
        members=users,
        admins=admins,
        vault=vault,
        menu=True,
        telnet=True,
        language='en',
        menu_dir=ROOT / 'menus',
        options=options,
    )
    admin, bob = Telnet(server.port), Telnet(server.port)
    try:
        login_members(admin, bob)
        check_role_menus(admin, bob)
        check_article_buffer(bob)
        check_mail_navigation(bob)
        check_scoped_files(bob)
        check_transfer_prompts(bob)
        check_logoff(bob)
    finally:
        admin.close()
        bob.close()
        server.close()


def check_optional_info(binary, board, users, options, info):
    # Missing and empty optional text are valid; malformed UTF-8 is rejected.
    for value in (None, b''):
        if value is None:
            info.unlink()
        else:
            info.write_bytes(value)
        server = Server(binary, board, members=users, options=options)
        server.close()
    info.write_bytes(b'\xff')
    result = subprocess.run(
        [binary, *options, '0', str(board), str(users)], capture_output=True, timeout=10
    )
    assert result.returncode != 0


def run(binary, ctl):
    binary, ctl = map(lambda path: str(Path(path).resolve()), (binary, ctl))
    with tempfile.TemporaryDirectory(prefix='stage67-ui-') as tmp:
        directory = Path(tmp)
        board = directory / 'notes'
        users = directory / 'members'
        vault = directory / 'vault'
        admins = directory / 'admins'
        info = directory / 'info'
        bye = directory / 'bye'
        info.write_text('SITE INFO 67\n')
        bye.write_text('GOODBYE 67\n')
        admins.write_text('1\n')

        def cli(*args):
            subprocess.run([ctl, *map(str, args)], check=True, capture_output=True)

        prepare_vault(cli, vault, directory)
        seed_messages(binary, board, users)
        options = [
            '--sysinfo',
            str(info),
            '--goodbye',
            str(bye),
            '--timezone',
            'Asia/Tokyo',
            '--help-dir',
            str(ROOT / 'help'),
        ]
        check_telnet_services(binary, board, users, admins, vault, options)
        check_optional_info(binary, board, users, options, info)
    print(
        'PASS stage67 Telnet reading, shared buffer, role menus, scope, questions, timezone, goodbye'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
