import pathlib
import sys
import tempfile
import subprocess
import hashlib
import struct
import datetime
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_notes import page
from test_telnet import Client as Telnet


def seed_dated_files(cli, vault, source):
    cli('init', vault)
    for i in range(12):
        cli('import', vault, source, f'file-{i + 1}.bin', 'old description')
    journal = vault / 'index.dat'
    raw = bytearray(journal.read_bytes())
    for i in range(12):
        pos = 8 + 640 * i
        stamp = int(datetime.datetime(2020, 1, i + 1, tzinfo=datetime.timezone.utc).timestamp())
        struct.pack_into('<Q', raw, pos + 12, stamp)
        raw[pos + 608 : pos + 640] = hashlib.sha256(raw[pos : pos + 608]).digest()
    journal.write_bytes(raw)
    return journal


def check_edit_and_restore(admin, reader, cmd, journal, vault):
    for command in ['FILEDESC 1 changed', 'FILERESTORE 1 CONFIRM']:
        cmd(reader, command, b'ERR vault denied')
    cmd(admin, 'FILEDESC 1 ' + ('説' * 80), b'FILE EDITED 1')
    before = journal.read_bytes()
    cmd(admin, 'FILEDESC 1 ' + ('説' * 80), b'FILE EDITED 1')
    assert before == journal.read_bytes()
    cmd(admin, 'FILEDESC 1 ' + ('x' * 241), b'ERR vault syntax')
    cmd(admin, 'FILEHIDE 1 CONFIRM', b'FILE HIDDEN 1')
    assert not page(reader, 'FILESEARCH file-1.bin')[1]
    cmd(admin, 'FILEDESC 1 restored text', b'FILE EDITED 1')
    blob = vault / '00000001.bin'
    blob.write_bytes(b'corrupt!')
    cmd(admin, 'FILERESTORE 1 CONFIRM', b'ERR vault storage')
    assert not page(reader, 'FILESEARCH file-1.bin')[1]
    blob.write_bytes(b'original')
    cmd(admin, 'FILERESTORE 1 CONFIRM', b'FILE RESTORED 1')
    before = journal.read_bytes()
    cmd(admin, 'FILERESTORE 1 CONFIRM', b'FILE RESTORED 1')
    assert before == journal.read_bytes()
    assert len(page(reader, 'FILESEARCH restored text')[1]) == 1


def check_news_dates(reader, cmd):
    rows = page(reader, 'FILENEWS 2020-01-05')[1]
    assert len(rows) == 8 and rows[0].startswith(b'FILEITEM 5 ')
    _, rows, next_ = page(reader, 'FILENEWS 2020-01-01')
    assert len(rows) == 8 and next_ == 9
    assert len(page(reader, f'FILENEWSFROM {next_} 2020-01-01')[1]) == 4
    assert not page(reader, 'FILENEWS 9999-12-31')[1]
    assert len(page(reader, 'FILENEWS 2000-02-29')[1]) == 8
    for date in [
        '2020-02-30',
        '2021-02-29',
        '1900-02-29',
        '2020-13-01',
        '2020-00-01',
        '2020-1-01',
        '2020-01-01junk',
    ]:
        cmd(reader, 'FILENEWS ' + date, b'ERR vault syntax')


def check_audit_events(admin):
    events = []
    cursor = 0
    while True:
        _, rows, cursor = page(admin, 'FILEAUDIT' + (f' {cursor}' if cursor else ''))
        events += rows
        if not cursor:
            break
    assert any(b' E\tlegacy-member:1' in r for r in events)
    assert any(b' S\tlegacy-member:1' in r for r in events)


def check_telnet_management(binary, data, args):
    bbs = Server(binary, data, **args, menu=True, telnet=True, language='en')
    client = Telnet(bbs.port)
    try:
        client.until()
        client.cmd('LOGIN alice', b'> ')
        client.cmd(PASSWORD)
        assert b'New files since' in client.cmd('FILENEWS 2020-01-01')
        client.cmd('1')
        assert b'file-12.bin' in client.cmd('+')
        assert b'Updated description' in client.cmd('FILEDESC 1 English')
        client.cmd('LANG ja')
        assert '説明を更新'.encode() in client.cmd('FILEDESC 1 日本語')
        client.cmd('FILEHIDE 1 CONFIRM')
        assert '再公開'.encode() in client.cmd('FILERESTORE 1 CONFIRM')
        client.cmd('VAULT')
        assert '新着ファイル'.encode() in client.cmd('N 2020-01-05')
    finally:
        client.close()
        bbs.close()


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())

    def cli(*args, okay=True):
        r = subprocess.run(
            [ctl, *map(str, args)], capture_output=True, text=True, encoding='utf-8', timeout=20
        )
        assert (r.returncode == 0) == okay, (args, r.stdout, r.stderr)
        return r.stdout

    def cmd(client, text, prefix):
        client.send((text + '\n').encode())
        r = client.line()
        assert r.startswith(prefix), (text, r)
        return r

    with tempfile.TemporaryDirectory(prefix='vmanage-') as d:
        root = pathlib.Path(d)
        vault = root / 'vault'
        source = root / 'source'
        source.write_bytes(b'original')
        journal = seed_dated_files(cli, vault, source)
        data = root / 'notes'
        users = root / 'members'
        admins = root / 'admins'
        admins.write_text('1\n')
        bbs = Server(binary, data, members=users)
        admin, reader = Client(bbs.port), Client(bbs.port)
        try:
            auth(admin, 'alice', True)
            auth(reader, 'bob', True)
        finally:
            admin.close()
            reader.close()
            bbs.close()
        args = dict(members=users, admins=admins, vault=vault)
        bbs = Server(binary, data, **args)
        admin, reader = Client(bbs.port), Client(bbs.port)
        try:
            auth(admin, 'alice')
            auth(reader, 'bob')
            check_edit_and_restore(admin, reader, cmd, journal, vault)
            check_news_dates(reader, cmd)
            check_audit_events(admin)
        finally:
            admin.close()
            reader.close()
            bbs.close()
        assert 'restored text' in cli('info', vault, 1)
        cli('describe', vault, 1, '')
        assert 'restored text' not in cli('info', vault, 1)
        cli('hide', vault, 1)
        cli('restore', vault, 1)
        check_telnet_management(binary, data, args)
        raw = journal.read_bytes()
        journal.write_bytes(raw[:-1])
        cli('list', vault, okay=False)
        assert journal.read_bytes() == raw[:-1]
    print(
        'PASS: admin metadata editing, empty/maximum text, no-op persistence, hidden-file editing, integrity-checked restore, audit, UTC date boundaries, pagination, JP/EN Telnet and corrupted journal rejection'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
