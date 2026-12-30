"""Operating quotas preserve old data; checkpoints follow displayed results."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile
import subprocess
import sqlite3
import time
import os
import hashlib
from test_board import Server, post, read
from test_runtime import Client
from test_telnet import Client as Telnet
from test_members import auth, PASSWORD
from test_stage58 import cmd

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from transfer_connectors import LineConnector, RemoteError


def create_existing_data(binary, board, members):
    server = Server(binary, board, members=members)
    client = Client(server.port)
    auth(client, 'admin', True)
    post(client, 'large old body', 'x' * 400)
    for n in range(4):
        post(client, f'checkpoint {n}', 'body')
    client.close()
    client = Client(server.port)
    auth(client, 'bob', True)
    client.close()
    server.close()


def configure_limits(admins, limits, db):
    admins.write_text('1\n')
    limits.write_text(
        'members=2\nboards=2\nbody_bytes=20\nfile_bytes=4\nbatch_files=1\nbatch_bytes=4\nconnections=8\ntransfers=1\ninput_bytes=2048\n'
    )
    options = ['--database', str(db), '--limits', str(limits)]
    return options


def check_article_limits(client):
    assert read(client, 1)[2] == 'x' * 400 + '\r\n'
    assert cmd(client, 'POST too large').startswith(b'EDIT')
    client.send(b'x' * 30 + b'\n')
    assert cmd(client, '.') == b'ERR body limit'
    cmd(client, '/CANCEL')
    assert cmd(client, 'BOARDSET 3|1|member|member|too many|info').startswith(b'ERR ')


def check_upload_limit(api):
    try:
        api.begin(5, hashlib.sha256(b'abcde').hexdigest(), 'too-big', 'description')
    except RemoteError:
        pass
    else:
        raise AssertionError('file quota bypassed')
    ident = api.begin(4, hashlib.sha256(b'abcd').hexdigest(), 'fits', 'description')
    api.write(ident, 0, b'abcd')
    api.finish(ident)


def check_reduced_limits(binary, board, members, vault_path, admins, options):
    server = Server(binary, board, members=members, vault=vault_path, admins=admins, options=options)
    client = Client(server.port)
    api = LineConnector('127.0.0.1', server.port, 'admin', PASSWORD)
    try:
        auth(client, 'admin')
        check_article_limits(client)
        check_upload_limit(api)
    finally:
        client.close()
        api.close()
        server.close()


def check_cancelled_page(client, db):
    client.cmd('PAGER ON')
    client.cmd('PAGER SIZE 80 8')
    client.cmd('CHECK ARTICLES HERE', b'[Enter/Q/OFF]> ')
    client.cmd('Q')
    time.sleep(0.2)
    with closing(sqlite3.connect(db)) as sql, sql:
        assert sql.execute('select count(*) from news_scoped where user=2').fetchone() == (
            0,
        )


def check_full_display(client, db):
    client.cmd('PAGER OFF')
    client.cmd('CHECK ARTICLES HERE')
    time.sleep(0.3)
    with closing(sqlite3.connect(db)) as sql, sql:
        row = sql.execute('select scope,stamp from news_scoped where user=2').fetchall()
        assert len(row) == 1 and row[0][0] == '1:0' and row[0][1] > 0, row


def check_display_progress(binary, board, members, options, db):
    # Auto check waits for the entire display; cancelling a final page does not commit.
    server = Server(
        binary, board, members=members, menu=True, telnet=True, language='en', options=options
    )
    client = Telnet(server.port)
    try:
        client.until()
        client.cmd('LOGIN bob', b'> ')
        client.cmd(PASSWORD)
        check_cancelled_page(client, db)
        check_full_display(client, db)
    finally:
        client.close()
        server.close()


def check_staging(directory):
    # All engines see the same staging quotas; no large allocation required.
    code = 'from pathlib import Path; from zmodem_connector import staged_files,TransferFailure; p=Path("batch");p.mkdir();(p/"a").write_bytes(b"abcd");staged_files(p,True);(p/"b").write_bytes(b"x");\ntry:staged_files(p,True)\nexcept TransferFailure:pass\nelse:raise AssertionError("batch quota")'
    env = dict(
        os.environ,
        PYTHONPATH=str(ROOT / 'scripts'),
        LINER_LIMIT_FILE='4',
        LINER_LIMIT_BATCH_FILES='1',
        LINER_LIMIT_BATCH_BYTES='4',
    )
    subprocess.run([sys.executable, '-c', code], cwd=directory, env=env, check=True)


def run(binary, ctl):
    binary, ctl = map(lambda directory: str(Path(directory).resolve()), (binary, ctl))
    with tempfile.TemporaryDirectory(prefix='limits-check67-') as tmp:
        directory = Path(tmp)
        board = directory / 'notes'
        members = directory / 'members'
        vault_path = directory / 'vault'
        db = directory / 'liner.sqlite'
        limits = directory / 'limits'
        admins = directory / 'admins'
        subprocess.run([ctl, 'init', str(vault_path)], check=True, capture_output=True)
        create_existing_data(binary, board, members)
        options = configure_limits(admins, limits, db)
        check_reduced_limits(binary, board, members, vault_path, admins, options)
        check_display_progress(binary, board, members, options, db)
        check_staging(directory)
    print(
        'PASS stage67 quotas preserve existing data; scoped auto checkpoint waits for display and respects cancellation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
