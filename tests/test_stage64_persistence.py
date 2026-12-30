"""Persist all three checkpoints and replay an interrupted group migration."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile
import subprocess
import sqlite3
import time
from test_board import Server, post
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd


def page(c, command):
    c.send((command + '\n').encode())
    lines = []
    while True:
        line = c.line()
        lines.append(line)
        if line.startswith(b'CHECK NEXT /'):
            return lines


def import_file(ctl, vault, source):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    source.write_bytes(b'file')
    subprocess.run(
        [ctl, 'import', str(vault), str(source), 'new.txt', 'new file'],
        check=True,
        capture_output=True,
    )


def seed_accounts_and_news(start, admins):
    server = start()
    admin = Client(server.port)
    alice = Client(server.port)
    try:
        auth(admin, 'admin', True)
        auth(alice, 'alice', True)
        for i in range(10):
            post(admin, f'old-{i}', 'old body')
        assert cmd(admin, 'MAIL SEND alice old-mail').startswith(b'MAIL EDIT')
        admin.send(b'old mail\n')
        assert cmd(admin, '.') == b'MAIL SENT 1'
        cmd(admin, 'MAIL EXIT')
    finally:
        admin.close()
        alice.close()
        server.close()
    admins.write_text('1\n')
    time.sleep(1.05)


def save_articles(alice):
    first = page(alice, 'CHECK ARTICLES')
    assert any(x.startswith(b'NEWS ') for x in first)
    assert cmd(alice, 'CHECK DONE') == b'ERR finish CHECK NEXT first'
    while not any(x == b'END NEXT 0' for x in first):
        first = page(alice, 'CHECK NEXT')
    assert cmd(alice, 'CHECK DONE') == b'CHECKPOINT SAVED'


def save_mail_and_files(alice):
    for kind, needle in [('MAIL', b'old-mail'), ('FILES', b'new.txt')]:
        lines = page(alice, 'CHECK ' + kind)
        assert needle in b'\n'.join(lines), lines
        assert any(x.endswith(b'END NEXT 0') for x in lines), lines
        assert cmd(alice, 'CHECK DONE') == b'CHECKPOINT SAVED'


def read_checkpoints(board):
    with closing(sqlite3.connect(str(board) + '.features.sqlite')) as db, db:
        saved = db.execute('select kind,stamp from news where user=2 order by kind').fetchall()
    assert len(saved) == 3 and all(x[1] > 0 for x in saved)
    return saved


def save_checkpoints_and_group(start, board):
    server = start()
    admin = Client(server.port)
    alice = Client(server.port)
    try:
        auth(admin, 'admin')
        auth(alice, 'alice')
        save_articles(alice)
        save_mail_and_files(alice)
        saved = read_checkpoints(board)
        assert cmd(admin, 'BOARDSET 2|1|l2+g10|l2+g10|Group|guide') == b'BOARD UPDATED 2'
        assert cmd(admin, 'GROUP 2 10').startswith(b'RIGHTS 2')
    finally:
        admin.close()
        alice.close()
        server.close()
    return saved


def interrupt_group_move(board):
    # Simulate a durable move intent followed by process loss before either journal changes.
    with closing(sqlite3.connect(str(board) + '.features.sqlite')) as db, db:
        db.execute('insert into group_moves values(2,1,10,11,0)')


def check_migrated_rights(admin, alice):
    assert b'g11' in cmd(admin, 'BOARDINFO 2')
    assert cmd(alice, 'BOARD 2').startswith(b'BOARD 2')
    assert b'11' in cmd(admin, 'RIGHTS 2')
    cmd(alice, 'BOARD 1')


def cancel_news_checks(alice):
    for kind in ['ARTICLES', 'MAIL', 'FILES']:
        lines = page(alice, 'CHECK ' + kind)
        assert any(x.endswith(b'END NEXT 0') for x in lines), lines
        assert not any(b'old-' in x or b'new.txt' in x for x in lines), lines
        assert cmd(alice, 'CHECK CANCEL') == b'CHECK CANCELLED'


def check_recovered_state(board, saved):
    with closing(sqlite3.connect(str(board) + '.features.sqlite')) as db, db:
        assert (
            db.execute('select kind,stamp from news where user=2 order by kind').fetchall() == saved
        )
        assert db.execute('select done from group_moves').fetchone() == (1,)


def check_recovery(start, board, saved):
    server = start()
    admin = Client(server.port)
    alice = Client(server.port)
    try:
        auth(admin, 'admin')
        auth(alice, 'alice')
        check_migrated_rights(admin, alice)
        cancel_news_checks(alice)
        check_recovered_state(board, saved)
    finally:
        admin.close()
        alice.close()
        server.close()


def run(binary, ctl):
    binary, ctl = [str(Path(x).resolve()) for x in (binary, ctl)]
    with tempfile.TemporaryDirectory(prefix='stage64-persistence-') as d:
        directory = Path(d)
        board = directory / 'notes'
        users = directory / 'members'
        admins = directory / 'admins'
        vault = directory / 'vault'
        source = directory / 'source'
        import_file(ctl, vault, source)

        def start():
            return Server(
                binary,
                board,
                members=users,
                admins=admins if admins.exists() else None,
                vault=vault,
                language='en',
            )

        seed_accounts_and_news(start, admins)
        saved = save_checkpoints_and_group(start, board)
        interrupt_group_move(board)
        check_recovery(start, board, saved)
    print(
        'PASS: separate article/mail/file checkpoints, pagination completion, cancellation/restart, interrupted group intent recovery'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
