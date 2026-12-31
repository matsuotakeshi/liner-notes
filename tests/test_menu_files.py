"""External UTF-8 menu files: literal display, startup validation and restart."""

import os
import pathlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_ui import Menu
from test_telnet import Client as TelnetClient


def prepare_menus(directory):
    folder = directory / 'custom menus'
    folder.mkdir()
    japanese, english = folder / 'ja.txt', folder / 'en.txt'
    japanese.write_bytes('\ufeff外部メニュー 日本語\nV: 操作履歴\n100% %n %s\n'.encode())
    english.write_bytes(b'External menu\r\nV: History\r\nM: Menu\r\n')
    return folder, japanese, english


def check_language_isolation(binary, directory, folder, english):
    server = Server(binary, directory / 'data', menu=True, menu_dir=folder)
    client, peer = Menu(server.port), Menu(server.port)
    try:
        assert '外部メニュー 日本語' in client.until()
        assert '外部メニュー 日本語' in peer.until()
        assert '100% %n %s' in client.cmd('?')
        client.cmd('LANG en')
        assert 'External menu' in client.cmd('MENU')
        assert '外部メニュー 日本語' in peer.cmd('MENU')
        assert '管理者権限が必要' in peer.cmd('AUDIT')
        english.write_bytes(b'Reloaded menu\n')
        assert 'External menu' in client.cmd('MENU')  # Startup snapshot, no partial live reload.
        client.cmd('RAW', 'RAW\r\n')
        assert 'External menu' in client.cmd('MENU')
    finally:
        client.close()
        peer.close()
        server.close()


def check_telnet_reload(binary, directory, folder):
    server = Server(
        binary, directory / 'data', menu=True, menu_dir=folder, language='en', telnet=True
    )
    client = TelnetClient(server.port)
    try:
        assert b'Reloaded menu\r\n' in client.until()
        client.cmd('LANG ja')
        assert '外部メニュー'.encode() in client.cmd('MENU')
    finally:
        client.close()
        server.close()


def start_with_data_path(binary, folder, untouched):
    result = subprocess.run(
        [binary, '--menu-dir', str(folder), '0', str(untouched)],
        capture_output=True,
        timeout=5,
    )
    return result


def check_invalid_menus(binary, directory, folder, japanese):
    good = japanese.read_bytes()
    for content in [
        b'',
        b'\xef\xbb\xbf',
        b'x' * 4097,
        b'bad\0text',
        b'\x1b[2J',
        b'\xff',
        b'\xc0\xaf',
        b'\xed\xa0\x80',
        b'\xf4\x90\x80\x80',
        b'\xe3\x81',
        b'\xc2\x85',
    ]:
        japanese.write_bytes(content)
        untouched = directory / 'must-not-create'
        result = start_with_data_path(binary, folder, untouched)
        assert result.returncode and b'menus:' in result.stderr and not untouched.exists()
        assert japanese.read_bytes() == content
    japanese.write_bytes(good)


def check_missing_menu(binary, folder, english):
    english.unlink()
    result = subprocess.run(
        [binary, '--menu-dir', str(folder), '0'], capture_output=True, timeout=5
    )
    assert result.returncode and b'menus:' in result.stderr


def check_absent_directory(binary, directory):
    server = Server(binary, directory / 'data', menu=True)
    client = Menu(server.port)
    try:
        assert 'Liner notes' in client.until()  # No default folder: built-in fallback.
    finally:
        client.close()
        server.close()


def check_default_files(binary, directory):
    default = directory / 'menus'
    default.mkdir()
    (default / 'ja.txt').write_bytes('既定メニュー\n'.encode())
    (default / 'en.txt').write_bytes(b'Default external menu\n')
    server = Server(binary, directory / 'data', menu=True)
    client = Menu(server.port)
    try:
        assert '既定メニュー' in client.until()
        client.cmd('LANG en')
        assert 'Default external menu' in client.cmd('MENU')
    finally:
        client.close()
        server.close()


def check_default_directory(binary, directory):
    old = os.getcwd()
    try:
        os.chdir(directory)
        check_absent_directory(binary, directory)
        check_default_files(binary, directory)
    finally:
        os.chdir(old)


def check_section_snapshot(binary, directory, folder, english):
    # Optional RTBBS sections use the selected language, are loaded once,
    # and fall back to the standard legacy section when missing.
    english.write_bytes(b'Main external\n')
    section = folder / 'settings-en.txt'
    section.write_bytes(b'Custom INSTALL 100%\n')
    server = Server(binary, directory / 'data', menu=True, menu_dir=folder, language='en')
    client = Menu(server.port)
    try:
        client.until()
        assert 'Custom INSTALL 100%' in client.cmd('I')
        section.write_bytes(b'Changed INSTALL\n')
        assert 'Custom INSTALL 100%' in client.cmd('?')
        client.cmd('LANG ja')
        assert '個人設定' in client.cmd('?')
        client.cmd('0')
        assert '外部メニュー' in client.cmd('MENU')
    finally:
        client.close()
        server.close()
    return section


def check_invalid_sections(binary, directory, folder, section):
    for content in [b'', b'x' * 4097, b'\xff', b'\x1b[2J']:
        section.write_bytes(content)
        untouched = directory / 'invalid-section-data'
        result = start_with_data_path(binary, folder, untouched)
        assert result.returncode and not untouched.exists()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='menu-files-') as d:
        directory = pathlib.Path(d)
        folder, japanese, english = prepare_menus(directory)
        check_language_isolation(binary, directory, folder, english)
        check_telnet_reload(binary, directory, folder)
        print(
            'PASS: UTF-8/BOM/LF/CRLF, literal percent signs, language isolation, RAW/MENU, Telnet and restart reload'
        )

        check_invalid_menus(binary, directory, folder, japanese)
        check_missing_menu(binary, folder, english)
        print(
            'PASS: invalid, empty, oversized and missing explicit files fail before data creation without modifying menus'
        )

        check_default_directory(binary, directory)
        print('PASS: default menus directory and backwards-compatible fallback when absent')
        section = check_section_snapshot(binary, directory, folder, english)
        check_invalid_sections(binary, directory, folder, section)
        print('PASS: optional RTBBS sections, language fallback, startup snapshot and validation')


if __name__ == '__main__':
    run(sys.argv[1])
