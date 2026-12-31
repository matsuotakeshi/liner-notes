import pathlib
import sys
import tempfile
from test_board import Server, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_ui import Menu
from chat_fixture import command
from test_preview import preview
from test_stage64_details import until


def register_members(binary, data, users, admins):
    server = Server(binary, data, members=users)
    alice = Client(server.port)
    bob = Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        server.close()
    admins.write_text('1\n')


def write_custom_menus(directory, banner):
    banner.write_text('Custom welcome 日本語\n', encoding='utf-8')
    menus = directory / 'menus'
    menus.mkdir()
    for lang in ('ja', 'en'):
        (menus / (lang + '.txt')).write_text(
            'CUSTOM MENU\n[ADMIN]\nPRIVATE ADMIN LINK\n[/ADMIN]\n', encoding='utf-8'
        )
    return menus


def check_guest_and_member(alice, bob):
    out = alice.until()
    assert 'Custom welcome 日本語' in out and 'PRIVATE ADMIN LINK' not in out
    bob.until()
    assert 'HELP ADMIN' not in bob.cmd('HELP')
    denied = bob.cmd('HELP ADMIN')
    assert 'HIDE' not in denied and 'SUSPEND' not in denied
    bob.cmd('LOGIN bob', '> ')
    bob.cmd(PASSWORD)
    assert 'PRIVATE ADMIN LINK' not in bob.cmd('MENU')


def check_admin_help_and_logout(alice, bob):
    alice.cmd('LOGIN alice', '> ')
    assert 'ADMIN' in alice.cmd(PASSWORD)
    assert 'PRIVATE ADMIN LINK' in alice.cmd('MENU')
    assert 'HELP ADMIN' in alice.cmd('HELP')
    assert 'HIDE' in alice.cmd('HELP ADMINBOARDS')
    index = alice.cmd('HELP')
    assert index.index('HELP MAIL') < index.index('HELP PROFILE')
    assert '/KICK' not in bob.cmd('HELP CHAT')
    assert 'FILEHIDE' not in bob.cmd('HELP FILES')
    alice.cmd('LOGOUT')
    assert 'HELP ADMIN' not in alice.cmd('MENU')


def check_role_menus(binary, data, users, admins, lang, menus, banner):
    server = Server(
        binary,
        data,
        members=users,
        admins=admins,
        menu=True,
        language=lang,
        menu_dir=menus,
        options=['--banner', str(banner)],
    )
    alice = Menu(server.port)
    bob = Menu(server.port)
    try:
        check_guest_and_member(alice, bob)
        check_admin_help_and_logout(alice, bob)
    finally:
        alice.close()
        bob.close()
        server.close()


def check_optional_banner(binary, data, users, banner):
    # Empty and absent banner both allow normal startup.
    for empty in (True, False):
        if empty:
            banner.write_bytes(b'')
        else:
            banner.unlink()
        server = Server(binary, data, members=users, options=['--banner', str(banner)])
        server.close()


def check_line_operations(alice):
    command(alice, 'POST classic', b'EDIT')
    alice.send(b'first\nsecond\n')
    command(alice, '/E', b'Line editor')
    alice.send(b'I2\ninserted\n//\n')
    alice.expect(b'DRAFT LINE INSERTED')
    assert preview(alice)[2] == b'first\r\ninserted\r\nsecond\r\n'
    alice.send(b'D2\n')
    assert preview(alice)[2] == b'first\r\nsecond\r\n'
    command(alice, '/UNDO', b'DRAFT UNDONE')
    assert preview(alice)[2] == b'first\r\ninserted\r\nsecond\r\n'
    alice.send(b'E2\nreplacement\n')
    alice.expect(b'DRAFT LINE REPLACED')
    alice.send(b'Q2-3\n')
    assert preview(alice)[2] == b'first\r\n> replacement\r\n> second\r\n'


def check_article_resume(alice):
    command(alice, '/SAVE', b'DRAFT STORED')
    command(alice, '/CANCEL', b'CANCELLED')
    command(alice, 'RESUME', b'DRAFT RESUMED')
    assert preview(alice)[2] == b'first\r\n> replacement\r\n> second\r\n'
    command(alice, '/EDITOR BETA', b'Beta editor')
    command(alice, '//', b'SAVED 1')
    assert read(alice, 1)[2].startswith('first')


def check_mail_editor(alice):
    command(alice, 'EDITOR LINE', b'Line editor')
    command(alice, 'MAIL SEND bob classic-mail', b'MAIL EDIT')
    alice.send(b'A\nmail text\n//\n')
    alice.expect(b'DRAFT LINE INSERTED')
    alice.send(b'0\n')
    until(alice, b'> ')
    command(alice, 'W', b'MAIL SENT 1')
    command(alice, 'MAIL 0', b'MAIL CLOSED')


def check_line_limit(alice):
    command(alice, 'POST limits', b'EDIT')
    alice.send(b'A\n' + b'x' * 1024 + b'\n//\n')
    alice.expect(b'DRAFT LINE INSERTED')
    assert len(preview(alice)[2]) == 1026
    command(alice, '/CANCEL', b'CANCELLED')


def check_classic_editor(binary, data, users):
    server = Server(binary, data, members=users, language='en')
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        alice.send(b'LANG en\n')
        alice.line()
        check_line_operations(alice)
        check_article_resume(alice)
        check_mail_editor(alice)
        check_line_limit(alice)
    finally:
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='ui56-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        admins = directory / 'admins'
        banner = directory / 'banner'
        register_members(binary, data, users, admins)
        menus = write_custom_menus(directory, banner)
        for lang in ('ja', 'en'):
            check_role_menus(binary, data, users, admins, lang, menus, banner)
        check_optional_banner(binary, data, users, banner)
        check_classic_editor(binary, data, users)
    print(
        'PASS: bilingual role menus/help, admin always visible, external/empty/missing banners; classic editor insert/replace/range quote/delete/undo/save/resume/article/mail'
    )


if __name__ == '__main__':
    run(sys.argv[1])
