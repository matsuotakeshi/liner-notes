"""Vault-owned categories/search/audit, legacy records, access and durability."""

import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_notes import page
from test_telnet import Client as Telnet


def seed_legacy_catalog(cli, vault, source):
    cli('init', vault)
    for i in range(1, 13):
        cli('import', vault, source, f'doc-{i}.txt', '日本語の資料 Alpha')
    journal = vault / 'index.dat'
    # A genuine stage33-style D record has no actor/time fields of its own.
    legacy = bytearray(journal.read_bytes()[8:648])
    legacy[0] = ord('D')
    legacy[608:] = hashlib.sha256(legacy[:608]).digest()
    with journal.open('ab') as f:
        f.write(legacy)
    prefix = journal.read_bytes()
    assert 'actor=unknown' in cli('audit', vault)
    for i in range(2, 12):
        cli('category', vault, i, '資料 Docs')
    cli('category', vault, 12, 'Tools')
    assert journal.read_bytes().startswith(prefix)
    assert '10 資料 Docs' in cli('categories', vault)
    assert len(cli('search', vault, 'aLpHa').splitlines()) == 11
    assert len(cli('in', vault, '資料 Docs').splitlines()) == 10
    assert 'CATEGORY 資料 Docs' in cli('info', vault, 2)
    for invalid in ['x\x1by', 'x' * 49]:
        cli('category', vault, 2, invalid, ok=False)
    saved = journal.read_bytes()
    cli('category', vault, 2, '資料 Docs')
    assert journal.read_bytes() == saved
    return journal


def check_member_search(reader, guest):
    for cmd in ['FILEAUDIT', 'FILECATEGORIES', 'FILESEARCH Alpha', 'FILESIN Tools']:
        expect(guest, cmd, 'ERR login required')
    expect(reader, 'FILEAUDIT', 'ERR vault denied')
    expect(reader, 'FILECATEGORY 2 Stolen', 'ERR vault denied')
    header, rows, next_ = page(reader, 'FILESEARCH aLpHa')
    assert header == b'FILESEARCH aLpHa' and len(rows) == 8 and next_ == 10
    assert len(page(reader, f'FILESEARCHFROM {next_} aLpHa')[1]) == 3
    assert len(page(reader, 'FILESIN 資料 Docs')[1]) == 8
    assert len(page(reader, 'FILESINFROM 10 資料 Docs')[1]) == 2
    assert page(reader, 'FILESIN -')[1] == []
    assert page(reader, 'FILESEARCH doc-1.txt')[1] == []  # legacy hidden file
    cats = page(reader, 'FILECATEGORIES')[1]
    assert b'VCATEGORY 10 ' + '資料 Docs'.encode() in cats


def check_category_audit(admin):
    for cmd in [
        'FILESEARCHFROM 0 a',
        'FILECATEGORY 2',
        'FILEAUDIT 2147483647',
        'FILECATEGORIES 2147483647',
        'FILESIN ' + ('x' * 49),
    ]:
        expect(admin, cmd, 'ERR vault syntax')
    expect(admin, 'FILECATEGORY 2 Tools', 'FILE CATEGORY 2')
    audit = []
    cursor = 0
    while True:
        _, rows, cursor = page(admin, 'FILEAUDIT' + (f' {cursor}' if cursor else ''))
        audit += rows
        if not cursor:
            break
    assert (
        len(audit) == 25
        and b'\tlegacy-member:1\t' + '資料 Docs'.encode() + b'\tTools' in audit[-1]
    )


def check_hidden_category(admin, reader, journal, cli, vault):
    expect(admin, 'FILEHIDE 2 CONFIRM', 'FILE HIDDEN 2')
    assert not page(reader, 'FILESEARCH doc-2.txt')[1]
    assert page(reader, 'FILESIN Tools')[1] == [b'FILEITEM 12 8 doc-12.txt']
    assert b'VCATEGORY 1 Tools' in page(reader, 'FILECATEGORIES')[1]
    saved = journal.read_bytes()
    expect(admin, 'FILEHIDE 2 CONFIRM', 'FILE HIDDEN 2')
    assert journal.read_bytes() == saved
    expect(admin, 'FILECATEGORY 2 Hidden', 'ERR no file')
    cli('category', vault, 12, 'CLI change')
    assert len(page(reader, 'FILESIN CLI change')[1]) == 1
    expect(admin, 'FILECATEGORY 12 -', 'FILE CATEGORY 12')
    assert len(page(reader, 'FILESIN -')[1]) == 1


def check_telnet_catalog(binary, data, args):
    bbs = Server(binary, data, **args, menu=True, telnet=True, language='en')
    admin, reader = Telnet(bbs.port), Telnet(bbs.port)
    try:
        for client, user in [(admin, 'alice'), (reader, 'bob')]:
            client.until()
            client.cmd('LOGIN ' + user, b'> ')
            client.cmd(PASSWORD)
        admin.cmd('PAGER OFF')
        reader.cmd('PAGER OFF')
        assert b'Vault search' in admin.cmd('FILESEARCH Alpha')
        assert b'Category: ' + '資料 Docs'.encode() in admin.cmd('3')
        assert b'doc-12.txt' in admin.cmd('+')  # details preserve search cursor
        assert b'Category:' in admin.cmd('FILESIN 資料 Docs')
        assert b'doc-11.txt' in admin.cmd('+')
        assert b'Vault categories' in admin.cmd('FILECATEGORIES')
        assert b'FILESIN category' in admin.cmd('2')  # no accidental article navigation
        assert b'permission' in reader.cmd('FILEAUDIT')
        audit_page = admin.cmd('FILEAUDIT')
        assert b'Vault audit' in audit_page and b'Actor:' in audit_page, audit_page
        assert b'#5 File' in admin.cmd('+')
        assert b'FILE id' in admin.cmd('2')
        admin.cmd('LANG ja')
        assert '保管庫の操作履歴'.encode() in admin.cmd('FILEAUDIT')
        assert 'カテゴリ'.encode() in admin.cmd('FILECATEGORIES')
        assert '保管庫検索'.encode() in admin.cmd('FILESEARCH 日本語')
        admin.cmd('LANG en')
        admin.cmd('PAGER SIZE 80 5')
        admin.cmd('PAGER ON')
        response = admin.cmd('FILEAUDIT', b'[Enter/Q/OFF]> ')
        assert b'[Enter/Q/OFF]> ' in response
        admin.cmd('q')
        admin.cmd('PAGER OFF')
    finally:
        admin.close()
        reader.close()
        bbs.close()


def check_damaged_and_full_journal(cli, journal, vault):
    saved = journal.read_bytes()
    # A partial change cannot turn into an unlogged success; reject unchanged.
    journal.write_bytes(saved[:-1])
    cli('list', vault, ok=False)
    assert journal.read_bytes() == saved[:-1]
    # Even a rechecksummed control-character actor is rejected.
    bad = bytearray(saved)
    last = len(bad) - 640
    bad[last + 24] = 27
    bad[last + 608 :] = hashlib.sha256(bad[last : last + 608]).digest()
    journal.write_bytes(bad)
    cli('audit', vault, ok=False)
    assert journal.read_bytes() == bad
    journal.write_bytes(saved)
    # Bounded journal: generate valid alternating category changes up to cap.
    record = bytearray(saved[-640:])
    assert record[0] == ord('C')
    count = (len(saved) - 8) // 640
    with journal.open('ab') as f:
        for i in range(count, 10000):
            category = b'a' if (i - count) % 2 == 0 else b'b'
            record[20:24] = struct.pack('<I', 1)
            record[104:153] = category + b'\0' * 48
            record[608:] = hashlib.sha256(record[:608]).digest()
            f.write(record)
    full = journal.read_bytes()
    cli('category', vault, 12, 'limit', ok=False)
    cli('hide', vault, 12, ok=False)
    assert journal.read_bytes() == full and 'doc-12.txt' in cli('list', vault)


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())

    def cli(*args, ok=True):
        r = subprocess.run(
            [ctl, *map(str, args)], capture_output=True, text=True, encoding='utf-8', timeout=15
        )
        assert (r.returncode == 0) == ok, (args, r.stdout, r.stderr)
        return r.stdout

    with tempfile.TemporaryDirectory(prefix='vault-catalog-') as d:
        root = pathlib.Path(d)
        vault = root / 'vault'
        source = root / 'source'
        source.write_bytes(b'original')
        journal = seed_legacy_catalog(cli, vault, source)
        data = root / 'bbs'
        users = root / 'users'
        admins = root / 'admins'
        bbs = Server(binary, data, members=users)
        admin, reader = Client(bbs.port), Client(bbs.port)
        try:
            auth(admin, 'alice', True)
            auth(reader, 'bob', True)
        finally:
            admin.close()
            reader.close()
            bbs.close()
        admins.write_text('1\n')
        args = dict(members=users, admins=admins, vault=vault)
        stores = {
            f: f.read_bytes()
            for f in root.iterdir()
            if f.is_file()
            and '-index.sqlite' not in f.name
            and (f.name.startswith('bbs') or f.name == 'users')
        }
        bbs = Server(binary, data, **args)
        admin, reader, guest = Client(bbs.port), Client(bbs.port), Client(bbs.port)
        try:
            auth(admin, 'alice')
            auth(reader, 'bob')
            check_member_search(reader, guest)
            check_category_audit(admin)
            check_hidden_category(admin, reader, journal, cli, vault)
        finally:
            admin.close()
            reader.close()
            guest.close()
            bbs.close()
        assert all(f.read_bytes() == content for f, content in stores.items() if f.name != 'users')
        assert (root / 'users').read_bytes().startswith(stores[root / 'users'])
        assert 'actor=legacy-member:1' in cli('audit', vault) and 'actor=local-operator' in cli(
            'audit', vault
        )
        check_telnet_catalog(binary, data, args)
        assert all(f.read_bytes() == content for f, content in stores.items() if f.name != 'users')
        assert (root / 'users').read_bytes().startswith(stores[root / 'users'])
        print(
            'PASS: independent category/search/audit, permissions, legacy unknown actor, no-op records, live changes, durable actors, bilingual Telnet, pagination and BBS store isolation'
        )
        check_damaged_and_full_journal(cli, journal, vault)
        print(
            'PASS: truncated/rechecksummed journal refusal and event-limit writes fail without losing readable files'
        )


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2])
