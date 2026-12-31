"""Stage68: scope, read filters, disconnect persistence (real TCP)."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile
import time
from connection_fixture import station_client
from test_board import Server, post
from test_runtime import Client
from member_fixture import login_member
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_stage58 import cmd


def seed_board_scope(client):
    post(client, 'match first', 'MATCH FIRST')
    cmd(client, 'BOARD 2')
    post(client, 'match child', 'MATCH CHILD')
    post(client, 'noise', 'NOISE')
    post(client, 'match last', 'MATCH LAST')
    cmd(client, 'BOARD 3')
    post(client, 'match outside', 'OUTSIDE')
    cmd(client, 'BOARD 1')


def check_subtree_rows(client):
    client.send(b'CHECK ARTICLES SUBTREE\n')
    rows = []
    while True:
        line = client.line()
        rows.append(line)
        if line.startswith(b'CHECK END'):
            break
        if line.startswith(b'END NEXT'):
            break
    data = b'\n'.join(rows)
    assert b'match child' in data and b'match first' in data and b'outside' not in data, data


def check_subtree_listing(binary, notes, users, board_catalog, db_options, database):
    server = Server(binary, notes, members=users, catalog=board_catalog, options=db_options)
    with station_client(server, Client) as client:
        auth(client, 'alice', not database)
        if not database:
            seed_board_scope(client)
        check_subtree_rows(client)


def login_alice(client):
    login_member(client, 'alice', PASSWORD)


def check_filtered_scan(terminal):
    login_alice(terminal)
    terminal.cmd('LANG EN')
    terminal.cmd('PAGER OFF')
    data = terminal.cmd('SCAN ASC SUBTREE alice match')
    assert b'MATCH FIRST' in data, data
    assert b'MATCH CHILD' in terminal.cmd('')
    assert b'MATCH CHILD' in terminal.cmd('L')
    assert b'MATCH LAST' in terminal.cmd('')
    assert b'MATCH CHILD' in terminal.cmd('P')
    terminal.cmd('STOP')


def check_saved_preferences(terminal):
    login_alice(terminal)
    value = terminal.cmd('PREFS')
    assert b'ja' in value and b'ON' in value, value
    terminal.cmd('PAGER OFF')


def check_terminal_reconnect(binary, notes, users, board_catalog, db_options):
    server = Server(
        binary,
        notes,
        members=users,
        catalog=board_catalog,
        menu=True,
        telnet=True,
        language='en',
        options=db_options,
    )
    with closing(server):
        with closing(Telnet(server.port)) as terminal:
            check_filtered_scan(terminal)
            terminal.cmd('LANG JA')
            terminal.cmd('PAGER ON')
        time.sleep(0.3)
        with closing(Telnet(server.port)) as reconnected:
            check_saved_preferences(reconnected)


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory() as tmp:
        station = Path(tmp)
        users = station / 'users'
        notes = station / 'notes'
        board_catalog = station / 'catalog'
        board_catalog.write_text(
            '1|0|member|member|Root|root\n2|1|member|member|Child|child\n3|0|member|member|Outside|outside\n'
        )
        for database in (False, True):
            db_options = ['--database', str(station / 'db')] if database else []
            check_subtree_listing(binary, notes, users, board_catalog, db_options, database)
            check_terminal_reconnect(binary, notes, users, board_catalog, db_options)
    print('PASS stage68 scoped news, filtered P/L, disconnect preferences, journal and SQLite')


if __name__ == '__main__':
    run(sys.argv[1])
