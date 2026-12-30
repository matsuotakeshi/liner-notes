"""Japanese/English menus, private reports and paging through real sessions."""

import pathlib
import sys
import tempfile
import subprocess
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from contextlib import closing
from test_stage58 import LineConnector, receive


def register_members(binary, data, users, admins):
    station = Server(binary, data, members=users)
    for name in ('alice', 'bob'):
        connection = Client(station.port)
        auth(connection, name, True)
        connection.close()
    station.close()
    admins.write_text('1\n')


def seed_receipts(binary, data, users, admins, vault, ctl, directory):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    payload = directory / 'payload'
    payload.write_bytes(b'fixture')
    subprocess.run(
        [ctl, 'import', str(vault), str(payload), 'fixture.bin', 'Fixture'],
        check=True,
        capture_output=True,
    )
    with closing(Server(binary, data, members=users, admins=admins, vault=vault)) as seed:
        with closing(LineConnector('127.0.0.1', seed.port, 'bob', PASSWORD)) as receiver:
            for _ in range(9):
                receive(receiver, 1)
                receiver.complete_download(1)


def customize_history(directory):
    reports = directory / 'local/ui/rtbbs/en/reports'
    reports.mkdir(parents=True)
    (reports / 'download-history-row.txt').write_text(
        'Receipt ${DOWNLOAD_SEQUENCE} for ${ITEM_ID}: ${ROW_AUTHOR} ${ITEM_SIZE} ${ROW_PROTOCOL}\n',
        encoding='utf8',
    )
    defaults = pathlib.Path(__file__).resolve().parents[1] / 'resources/default'
    return defaults


def login_readers(alice, bob, lang):
    for connection, name in ((alice, 'alice'), (bob, 'bob')):
        connection.cmd('LOGIN ' + name, b'> ')
        connection.cmd(PASSWORD)
        connection.cmd('LANG ' + lang)
        connection.cmd('PAGER OFF')


def check_private_reports(alice, bob, lang):
    admin = alice.cmd('?')
    ordinary = bob.cmd('?')
    assert b'BOARDSET' in admin and b'BOARDSET' not in ordinary
    report = bob.cmd('USERSTATS')
    assert ('ログイン' if lang == 'ja' else 'logins').encode() in report
    assert ('接続履歴' if lang == 'ja' else 'Connection history').encode() in bob.cmd('USERLOG')
    assert ('管理者' if lang == 'ja' else 'administrator').encode() in bob.cmd(
        'USERLOG ALL'
    ).lower()
    assert ('取得回数' if lang == 'ja' else 'download counts').encode() in bob.cmd('FILESTATS')
    assert ('ダウンロード履歴' if lang == 'ja' else 'Download history').encode() in alice.cmd(
        'FILEHISTORY'
    )
    denied = bob.cmd('FILEHISTORY 1')
    assert (
        '権限' if lang == 'ja' else 'permission'
    ).encode() in denied and b'Receipt ' not in denied, denied


def check_catalog_settings(alice, lang):
    assert ('保存' if lang == 'ja' else 'saved').encode() in alice.cmd(
        'BOARDSET 2|1|all|member|Title|Description'
    )
    assert b'Title|Description' in alice.cmd('BOARDINFO 2')
    assert ('変更履歴' if lang == 'ja' else 'settings history').encode() in alice.cmd('BOARDLOG')
    assert ('保存' if lang == 'ja' else 'saved').encode() in alice.cmd(
        'FILEBOARDSET -|member|member'
    )
    assert b'-|member|member' in alice.cmd('FILEBOARDINFO -')


def check_history_paging(alice):
    for i in range(12):
        alice.cmd(f'BOARDSET 2|1|all|member|Title{i}|Description')
    alice.cmd('PAGER ON')
    alice.cmd('PAGER SIZE 80 5')
    alice.sock.sendall(b'BOARDLOG\r\n')
    screen = alice.until(b'OFF]> ')
    assert b'OFF]>' in screen
    # PAGER OFF flushes the rest; + retrieves the next logical history page.
    alice.cmd('PAGER OFF')
    assert b'ERR ' not in alice.cmd('+')


def check_custom_receipts(alice, bob):
    for client, user in ((alice, 'alice'), (bob, 'bob')):
        client.until()
        client.cmd('LOGIN ' + user, b'> ')
        client.cmd(PASSWORD)
        client.cmd('LANG en')
        client.cmd('PAGER OFF')
    history = alice.cmd('FILEHISTORY 1')
    assert history.count(b'Receipt ') == 8 and b'7 LINE' in history, history
    tail = alice.cmd('+')
    assert tail.count(b'Receipt ') == 1 and b'Receipt 1 for 1:' in tail, tail
    assert b'File 1: 9 downloads' in bob.cmd('FILESTATS 1')
    denied = bob.cmd('FILEHISTORY 1')
    assert b'permission' in denied and b'Receipt ' not in denied, denied


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='stage58-ui-') as name:
        directory = pathlib.Path(name)
        data = directory / 'notes'
        users = directory / 'users'
        admins = directory / 'admins'
        vault = directory / 'vault'
        register_members(binary, data, users, admins)
        seed_receipts(binary, data, users, admins, vault, ctl, directory)
        defaults = customize_history(directory)
        for lang in ('ja', 'en'):
            station = Server(
                binary,
                data,
                members=users,
                admins=admins,
                vault=vault,
                menu=True,
                language=lang,
                telnet=True,
            )
            alice = bob = None
            try:
                # Native menu client handles the Telnet negotiation used by runtime.
                from test_telnet import Client as Telnet

                alice = Telnet(station.port)
                bob = Telnet(station.port)
                alice.until()
                bob.until()
                login_readers(alice, bob, lang)
                check_private_reports(alice, bob, lang)
                check_catalog_settings(alice, lang)
                check_history_paging(alice)
            finally:
                if alice:
                    alice.close()
                if bob:
                    bob.close()
                station.close()
        with closing(
            Server(
                binary,
                data,
                members=users,
                admins=admins,
                vault=vault,
                menu=True,
                language='en',
                telnet=True,
                options=[
                    "--display-dir",
                    str(defaults),
                    "--display-local-dir",
                    str(directory / "local"),
                ],
            )
        ) as server:
            with closing(Telnet(server.port)) as alice, closing(Telnet(server.port)) as bob:
                check_custom_receipts(alice, bob)
    print('PASS: Japanese/English reports and HELP/menu roles; Telnet and report paging ON/OFF')


if __name__ == '__main__':
    run(*sys.argv[1:])
