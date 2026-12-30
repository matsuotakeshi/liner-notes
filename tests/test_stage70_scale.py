from contextlib import closing
from pathlib import Path
import sys
import tempfile
import subprocess
import time
import sqlite3
import os
from test_board import Server, read, post
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows
from test_stage63_memory import rss


def start_server(binary, directory, options):
    return Server(binary, directory / 'notes', members=directory / 'members', options=options)


def measure_baseline(binary, directory, options):
    server = start_server(binary, directory, options)
    client = Client(server.port)
    try:
        auth(client, 'alice', True)
        client.close()
        client = Client(server.port)
        auth(client, 'bob', True)
        baseline = rss(server.proc)
    finally:
        client.close()
        server.close()
    return baseline


def check_loaded_articles(client, server, baseline):
    auth(client, 'alice')
    assert read(client, 12000)[2].startswith('scaled-body')
    assert post(client, 'next', 'body') == 12001
    loaded = rss(server.proc)
    assert loaded - baseline < 48 * 1024 * 1024, (baseline, loaded)
    assert any(b'scaled' in line for line in rows(client, 'FIND ALL * scaled-body'))
    assert cmd(client, 'SEEN 12000') == b'SEEN 12000'
    return loaded


def check_loaded_data(binary, directory, options, baseline):
    start = time.monotonic()
    server = start_server(binary, directory, options)
    client = Client(server.port)
    try:
        loaded = check_loaded_articles(client, server, baseline)
        client.close()
        client = Client(server.port)
        auth(client, 'bob')
        assert cmd(client, 'MAIL GET 12000') == b'MAIL IMPORTED TO BUFFER'
        print(
            'SCALE70 records=12000 articles+12000 mail RSS_DELTA_BYTES=',
            loaded - baseline,
            'START_AND_READ_SECONDS=',
            round(time.monotonic() - start, 2),
        )
    finally:
        client.close()
        server.close()


def check_integrity(database):
    with closing(sqlite3.connect(database)) as db, db:
        assert db.execute('PRAGMA integrity_check').fetchone() == ('ok',)
        assert db.execute('PRAGMA foreign_key_check').fetchall() == []


def check_restart(binary, directory, options):
    server = start_server(binary, directory, options)
    client = Client(server.port)
    try:
        auth(client, 'alice')
        assert read(client, 12001)[2] == 'body\r\n'
        assert post(client, 'after restart', 'body', 12001) == 12002
    finally:
        client.close()
        server.close()


def check_unread_index(directory):
    with closing(sqlite3.connect(str(directory / 'members') + '.mail.mail-index.sqlite')) as db, db:
        assert db.execute(
            'select count(*) from mail_flags where recipient=2 and unread=1 and deleted=0'
        ).fetchone() == (12000,)
        plan = ' '.join(
            str(r)
            for r in db.execute(
                'explain query plan SELECT count(*) FROM mail_flags WHERE recipient=2 AND unread=1 AND deleted=0'
            )
        )
        assert 'mail_unread' in plan, plan


def run(binary, generator):
    binary = str(Path(binary).resolve())
    generator = str(Path(generator).resolve())
    os.environ['LINER_TEST_START_TIMEOUT'] = '180'
    with tempfile.TemporaryDirectory(prefix='scale70-') as tmp:
        directory = Path(tmp)
        database = directory / 'liner.sqlite'
        options = [
            '--database-structured',
            str(database),
            '--max-articles',
            '0',
            '--max-mail',
            '0',
            '--max-user-posts',
            '0',
        ]
        baseline = measure_baseline(binary, directory, options)
        subprocess.run(
            [
                generator,
                database,
                directory / 'notes',
                str(directory / 'members') + '.mail',
                '12000',
            ],
            check=True,
        )
        check_loaded_data(binary, directory, options, baseline)
        check_integrity(database)
        check_restart(binary, directory, options)
        check_unread_index(directory)
    print('PASS large structured data, bounded resident memory and indexed unread count')


if __name__ == '__main__':
    run(*sys.argv[1:])
