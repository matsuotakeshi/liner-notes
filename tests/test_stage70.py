"""Schema 2, persisted editor options, hourly fallback and transfer-spool safety."""

from contextlib import closing, contextmanager
from pathlib import Path
import sys
import tempfile
import subprocess
import sqlite3
import json
import hashlib
from test_board import Server, post, read
from test_runtime import Client
from member_fixture import login_member
from test_members import auth, PASSWORD
from test_mail import send
from test_stage58 import cmd
from test_telnet import Client as Telnet

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from posix_locks import file_lock
import transfer_spool


def seed_records_and_options(binary, station, db_options):
    server = Server(binary, station / 'notes', members=station / 'members', options=db_options)
    with closing(server), closing(Client(server.port)) as client:
        auth(client, 'alice', True)
        assert post(client, 'first', 'small body') == 1
        assert post(client, 'large', 'A' * 3000) == 2
        assert send(client, 'alice', 'private', 'B' * 3000) == 1
        maximum = '\n'.join(['X' * 4094] * 64)
        assert post(client, 'maximum', maximum) == 3
        assert send(client, 'alice', 'maximum mail', maximum) == 2
        assert not cmd(client, 'EDITOR LINE').startswith(b'ERR ')
        assert cmd(client, 'PROTOCOL YMODEM') == b'PROTOCOL YMODEM'
        cmd(client, 'BUFFER')
        cmd(client, '/M')
        cmd(client, '/CANCEL')
    return maximum


def check_structured_rows(connection):
    assert connection.execute('select version from storage_meta').fetchone() == (5,)
    assert connection.execute(
        'select title,length(body) from article_records where record_id<=2 order by offset'
    ).fetchall() == [('first', 12), ('large', 3002)]
    assert connection.execute(
        "select login,length(salt),length(password_hash) from member_records where event_type=65"
    ).fetchone() == ('alice', 16, 32)
    assert connection.execute(
        'select count(*) from blocks where stream in (select stream from record_streams)'
    ).fetchone() == (0,)


def check_restored_content(client, maximum):
    auth(client, 'alice')
    assert read(client, 2)[2] == 'A' * 3000 + '\r\n'
    assert read(client, 3)[2] == maximum.replace('\n', '\r\n') + '\r\n'
    assert cmd(client, 'PROTOCOL') == b'PROTOCOL YMODEM'


def check_restarts(binary, station, db_options, maximum):
    # A clean restart and a crash both reconstruct bodies from authoritative rows.
    for crash in (True, False):
        server = Server(binary, station / 'notes', members=station / 'members', options=db_options)
        try:
            with closing(Client(server.port)) as client:
                check_restored_content(client, maximum)
                assert cmd(client, 'MAIL GET 1') == b'MAIL IMPORTED TO BUFFER'
        finally:
            server.close(crash=crash)


def notes_revision(db):
    with closing(sqlite3.connect(db)) as connection:
        return connection.execute(
            'select length,revision from streams where name=?', ('notes',)
        ).fetchone()


def check_rejected_write(station, db):
    atomic = station / 'atomic.c'
    atomic_exe = station / 'atomic'
    atomic.write_text(
        '#include <stdio.h>\n#include "storage_sqlite.h"\n#include <assert.h>\n#include <fcntl.h>\nint main(int n,char **v){assert(n==3);assert(storage_init_structured(v[1]));int fd=storage_open(v[2],O_RDWR,0600);assert(fd>=0);assert(storage_seek(fd,0,SEEK_END)>8);char bad[16]={0};assert(storage_write(fd,bad,16)==16);assert(storage_sync(fd)==-1);storage_close(fd);storage_shutdown();return 0;}\n'
    )
    subprocess.run(
        [
            'cc',
            '-std=c11',
            '-D_XOPEN_SOURCE=700',
            '-I' + str(ROOT / 'src'),
            '-I/usr/local/include',
            atomic,
            ROOT / 'src/storage_sqlite.c',
            '-L/usr/local/lib',
            '-lsqlite3',
            '-lcrypto',
            '-pthread',
            '-o',
            atomic_exe,
        ],
        check=True,
    )
    before = notes_revision(db)
    subprocess.run([atomic_exe, db, station / 'notes'], check=True)
    assert notes_revision(db) == before


@contextmanager
def logical_export(station, db):
    """Keep the restored files until the reader and its BBS have stopped."""
    import shutil

    backup = station.parent / (station.name + '-backup.tar.gz')
    export = station.parent / (station.name + '-export')
    try:
        tool = ROOT / 'scripts/maintenance.py'
        subprocess.run(
            [
                sys.executable,
                tool,
                'db-backup',
                '--root',
                station,
                '--database',
                db,
                '--board',
                'notes',
                '--members',
                'members',
                backup,
            ],
            check=True,
            capture_output=True,
        )
        subprocess.run(
            [sys.executable, tool, 'restore', backup, export], check=True, capture_output=True
        )
        yield export
    finally:
        if backup.exists():
            backup.unlink()
        if export.exists():
            shutil.rmtree(export)


def check_logical_restore(binary, station, db, maximum):
    with logical_export(station, db) as export:
        server = Server(binary, export / 'notes', members=export / 'members')
        with closing(server), closing(Client(server.port)) as client:
            check_restored_content(client, maximum)


def storage_version(database):
    with closing(sqlite3.connect(database)) as connection:
        return connection.execute('select version from storage_meta').fetchone()


def check_legacy_database_rejection(binary, station):
    # New-only option must reject an existing schema-1 DB.
    v1 = station / 'old.sqlite'
    server = Server(
        binary,
        station / 'oldnotes',
        members=station / 'oldmembers',
        options=['--database', str(v1)],
    )
    server.close()
    result = subprocess.run(
        [
            binary,
            '--database-structured',
            str(v1),
            '0',
            str(station / 'oldnotes'),
            str(station / 'oldmembers'),
        ],
        capture_output=True,
    )
    assert result.returncode and storage_version(v1) == (1,)


def check_hourly_greetings(station):
    # Every hour falls back to the preceding defined greeting, wrapping midnight.
    (station / 'greeting-00.txt').write_bytes(b'\xef\xbb\xbf')
    (station / 'greeting-18.txt').write_text('EVENING70\n')
    (station / 'greeting-06.txt').write_text('MORNING70\n')
    code = station / 'greet.c'
    exe = station / 'greet'
    code.write_text(
        '#include "menu.h"\n#include <assert.h>\n#include <string.h>\nint main(int n,char **v){assert(n==2);assert(login_text_load(v[1]));assert(strstr(hourly_greeting(0),"EVENING70"));assert(strstr(hourly_greeting(6),"MORNING70"));assert(strstr(hourly_greeting(17),"MORNING70"));assert(strstr(hourly_greeting(23),"EVENING70"));return 0;}\n'
    )
    subprocess.run(
        [
            'cc',
            '-std=c11',
            '-I' + str(ROOT / 'src'),
            code,
            ROOT / 'src/menu.c',
            ROOT / 'src/messages.c',
            '-o',
            exe,
        ],
        check=True,
    )
    subprocess.run([exe, station], check=True)


def check_saved_editor_settings(binary, station, db_options):
    # Editor auxiliaries survive a disconnect, including the numbered prompt.
    server = Server(
        binary,
        station / 'notes',
        members=station / 'members',
        options=db_options,
        menu=True,
        telnet=True,
        language='en',
    )
    with closing(server), closing(Telnet(server.port)) as terminal:
        login_member(terminal, 'alice', PASSWORD)
        terminal.cmd('I')
        settings = terminal.cmd('D')
        assert b'LINE NUMBERS ON' in settings and b'PROTOCOL YMODEM' in settings, settings


def restore_interrupted_transfer(root):
    identity = ['127.0.0.1', 2222, 'alice', 'line-v1', 'files']
    key = hashlib.sha256(json.dumps(identity).encode()).hexdigest()
    name = 'retained-' + key + '-fixture'
    work = root / name
    work.mkdir(mode=0o700)
    (work / 'data').mkdir(mode=0o700)
    (work / 'lock').touch(mode=0o600)
    meta = work / 'transfer.json'
    meta.write_text(json.dumps({'identity': identity, 'received': False}))
    meta.chmod(0o600)
    assert transfer_spool.manage(root, 'list')[0]['phase'] == 'interrupted'
    assert not transfer_spool.manage(root, 'restore', name)['applied'] and work.exists()
    transfer_spool.manage(root, 'restore', name, True)
    return identity, key


def check_active_transfer(root, work):
    with closing(file_lock(work / 'lock', create=False)):
        assert transfer_spool.manage(root, 'list')[0]['phase'] == 'active'


def check_removal_refusals(root, name, work, identity):
    meta = work / 'transfer.json'
    meta.write_text(json.dumps({'identity': identity, 'received': True}))
    try:
        transfer_spool.manage(root, 'remove', name, True)
        raise AssertionError('publication removed')
    except ValueError:
        pass
    meta.write_text(json.dumps({'identity': identity, 'received': False}))
    (work / 'data' / 'bad').symlink_to('/etc/passwd')
    try:
        transfer_spool.manage(root, 'remove', name, True)
        raise AssertionError('symlink accepted')
    except ValueError:
        pass
    (work / 'data' / 'bad').unlink()


def check_interrupted_transfer():
    with tempfile.TemporaryDirectory(prefix='spool70-') as tmp:
        root = Path(tmp)
        identity, key = restore_interrupted_transfer(root)
        name = 'pending-' + key
        work = root / name
        check_active_transfer(root, work)
        check_removal_refusals(root, name, work, identity)
        transfer_spool.manage(root, 'remove', name, True)
        assert not work.exists()


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='stage70-') as tmp:
        station = Path(tmp)
        db = station / 'liner.sqlite'
        db_options = ['--database-structured', str(db)]
        maximum = seed_records_and_options(binary, station, db_options)
        with closing(sqlite3.connect(db)) as connection, connection:
            check_structured_rows(connection)
        check_restarts(binary, station, db_options, maximum)
        check_rejected_write(station, db)
        check_logical_restore(binary, station, db, maximum)
        check_legacy_database_rejection(binary, station)
        check_hourly_greetings(station)
        check_saved_editor_settings(binary, station, db_options)
    check_interrupted_transfer()
    print(
        'PASS stage70 structured DB/restart/crash/logical backup, persistent editor/protocol, hourly fallback, spool preview/locks/publication/symlink safety'
    )


if __name__ == '__main__':
    run(sys.argv[1])
