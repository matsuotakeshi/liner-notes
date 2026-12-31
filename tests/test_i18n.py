"""Catalog contracts and language isolation through actual sockets."""

import json
import pathlib
import re
import subprocess
import sys
import tempfile
from test_board import Server, post, read
from test_ui import Menu
from test_members import PASSWORD

ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_catalog(file):
    rows = {}
    for line in file.read_text(encoding='utf-8').splitlines():
        if line.startswith('/*'):
            continue
        m = re.fullmatch(r'MESSAGE\((\w+), (".*")\)', line)
        assert m, (file, line)
        key, text = m[1], json.loads(m[2])
        assert key not in rows, (file, key, 'duplicate')
        assert text, (file, key, 'empty translation')
        rows[key] = text
    return rows


def check_message_formats(data):
    base = data['en']
    fmt = re.compile(r'%(?:[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?[hljztL]*[diouxXeEfFgGaAcsp]|%)')
    for lang, rows in data.items():
        assert rows.keys() == base.keys(), (lang, 'missing or extra message IDs')
        for key, text in rows.items():
            assert fmt.findall(text) == fmt.findall(base[key]), (lang, key, 'printf signature')
            assert '%' not in fmt.sub('', text), (lang, key, 'unsupported format')


def check_error_mappings():
    # Every existing user-visible error emitted by the runtime/worker must have a mapping.
    ui = (ROOT / 'src/ui.c').read_text(encoding='utf-8')
    # Preserve the former session.c coverage after decomposition. The classic
    # adapter was previously the separately included classic_commands.inc.
    session_sources = ['session.c'] + sorted(
        p.name
        for p in (ROOT / 'src').glob('session_*.c')
        if not p.name.endswith('_core.c') and p.name != 'session_classic.c'
    )
    worker_sources = ['board.c'] + sorted(p.name for p in (ROOT / 'src').glob('board_*.c'))
    runtime_sources = ['runtime.c'] + sorted(p.name for p in (ROOT / 'src').glob('runtime_*.c'))
    for name in runtime_sources + worker_sources + session_sources:
        source = (ROOT / 'src' / name).read_text(encoding='utf-8')
        errors = set(re.findall(r'"(ERR [^"\\]+)', source))
        missing = {error for error in errors if '"' + error + '"' not in ui}
        assert not missing, (name, missing)


def catalogs():
    data = {}
    for file in (ROOT / 'src/locales').glob('*.def'):
        rows = read_catalog(file)
        data[file.stem] = rows
    check_message_formats(data)
    check_error_mappings()
    print(
        'PASS: complete UTF-8 catalogs, unique IDs, printf signatures and all protocol error mappings'
    )


def check_guest_languages(alice, guest):
    assert 'Select board' in alice.until()
    assert 'Guest | Board' in guest.until()
    assert '日本語' in guest.cmd('LANG ja')
    assert 'ゲスト | ボード' in guest.cmd('LANG')
    assert 'Unknown command' in alice.cmd('bad-command')
    assert '操作が分かりません' in guest.cmd('bad-command')
    assert 'Unsupported language' in alice.cmd('LANG fr')
    assert 'Invalid UI name' in alice.cmd('UI ' + ('X' * 32))
    assert 'UI名が正しくありません' in guest.cmd('UI ' + ('X' * 32))
    assert 'Display language: en' in alice.cmd('LANG')


def register_and_select_board(alice):
    assert 'Username' in alice.cmd('REGISTER', '> ')
    assert 'Password' in alice.cmd('alice', '> ')
    assert 'Logged in as alice' in alice.cmd(PASSWORD)
    assert '談話室' in alice.cmd('B')
    selected = alice.cmd('1')
    assert 'Articles' in selected, repr(selected)


def check_original_text(alice):
    assert 'New note title' in alice.cmd('POST', '> ')
    assert 'Enter the body' in alice.cmd('日本語の題名', 'Body > ')
    alice.cmd('LANG ja', 'Body > ')
    alice.cmd('本文は翻訳しない', 'Body > ')
    assert 'Saved article #1' in alice.cmd('.')
    before = alice.cmd('1')
    assert 'Article #1' in before and 'LANG ja\r\n本文は翻訳しない' in before
    assert 'ボード 1 談話室 | 記事 1' in alice.cmd('LANG ja')
    after = alice.cmd('1')
    assert '記事 #1' in after and 'LANG ja\r\n本文は翻訳しない' in after
    alice.cmd('LANG en')
    assert 'Parent #0' in alice.cmd('1')


def check_reply_and_navigation(alice):
    assert 'Reply title' in alice.cmd('REPLY', '> ')
    alice.cmd('English reply', 'Body > ')
    alice.cmd('Unchanged body', 'Body > ')
    assert 'Saved article #2' in alice.cmd('.')
    assert 'Article #1' in alice.cmd('PARENT')
    assert 'Reply tree' in alice.cmd('TREE')
    assert 'Article #2' in alice.cmd('CHILD')
    assert 'No article in that direction' in alice.cmd('NEXT')
    assert 'Marked article #2 as read' in alice.cmd('SEEN')
    response = alice.cmd('SEEN NEXT')
    assert 'Article #1' in response
    assert 'No unread articles' in alice.cmd('SEEN NEXT')


def check_posting_permissions(alice, guest):
    alice.cmd('B')
    alice.cmd('2')
    alice.cmd('POST', '> ')
    assert 'cannot post' in alice.cmd('Forbidden')
    assert 'Please log in' in guest.cmd('LANG en') + guest.cmd('POST')
    guest.cmd('LANG ja')
    assert '先にL' in guest.cmd('POST')


def check_raw_pagination(alice, guest):
    alice.cmd('B')
    alice.cmd('1')
    alice.cmd('RAW', 'RAW\r\n')
    for i in range(8):
        post(alice, f'page-{i}', 'body')
    assert read(alice, 1)[2] == 'LANG ja\r\n本文は翻訳しない\r\n'
    assert 'Select board' in alice.cmd('MENU')
    assert '+: Next page' in alice.cmd('NOTES')
    alice.cmd('LANG ja')
    assert 'page-4' in alice.cmd('+')
    assert '次のページはありません' in guest.cmd('+')
    alice.cmd('LANG en')


def check_invalid_options(binary):
    for args in [['--lang', 'xx', '0'], ['--lang']]:
        result = subprocess.run([binary] + args, capture_output=True, timeout=5)
        assert result.returncode == 2 and b'invalid option' in result.stderr
    print('PASS: unsupported or missing startup language rejected')


def run(binary):
    catalogs()
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='i18n-') as d:
        directory = pathlib.Path(d)
        data = directory / 'data'
        users = directory / 'users'
        config = directory / 'boards'
        config.write_text('1|0|all|member|談話室\n2|1|all|none|Announcements\n', encoding='utf-8')
        server = Server(binary, data, members=users, catalog=config, menu=True, language='en')
        alice, guest = Menu(server.port), Menu(server.port)
        try:
            check_guest_languages(alice, guest)
            register_and_select_board(alice)
            check_original_text(alice)
            check_reply_and_navigation(alice)
            check_posting_permissions(alice, guest)
            check_raw_pagination(alice, guest)
            assert 'Logged out' in alice.cmd('LOGOUT')
            assert 'Display language: en' in alice.cmd('LANG')
            alice.close()
            alice = Menu(server.port)
            assert 'Guest | Board' in alice.until()
            assert 'ゲスト | ボード' in guest.cmd('LANG')
            print(
                'PASS: per-session languages, default, invalid locale, reconnect and RAW/MENU persistence'
            )
            print(
                'PASS: English registration/post/reply/navigation/unread/ACL; language switch preserves current article and page'
            )
            print('PASS: UTF-8 titles/body unchanged; LANG inside editor is stored as text')
        finally:
            alice.close()
            guest.close()
            server.close()
        check_invalid_options(binary)


if __name__ == '__main__':
    run(sys.argv[1])
