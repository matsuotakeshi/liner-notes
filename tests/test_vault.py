"""Independent vault CLI, BBS adapter, member authorization and real downloads."""

import base64
import hashlib
import importlib.util
import os
import pathlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_moderation import expect
from test_notes import page

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('vault_download', ROOT / 'scripts/vault-download.py')
downloader = importlib.util.module_from_spec(spec)
spec.loader.exec_module(downloader)


def check_cli_import_and_export(cli, root, vault, source, payload):
    first = cli('import', vault, source, '日本語.bin', 'binary test').stdout
    assert first.startswith('1 ') and hashlib.sha256(payload).hexdigest() in first
    original = source.read_bytes()
    for name in ['../escape', 'a/b', 'a\\b', 'a:b', '.', '..', 'x\x1by']:
        cli('import', vault, source, name, 'bad', ok=False)
    assert source.read_bytes() == original
    cli('export', vault, 1, root / 'export.bin')
    assert (root / 'export.bin').read_bytes() == payload
    cli('export', vault, 1, root / 'export.bin', ok=False)
    assert (root / 'export.bin').read_bytes() == payload
    empty = root / 'empty'
    empty.write_bytes(b'')
    cli('import', vault, empty, 'empty', 'zero bytes')
    cli('export', vault, 2, root / 'empty-copy')
    assert (root / 'empty-copy').read_bytes() == b''
    assert cli('list', vault).stdout == cli('in', vault, '-').stdout
    assert cli('search', vault, 'empty').stdout == cli('list', vault).stdout.splitlines(True)[1]
    for bad_id in ('0', '-1', '1x', '4294967296'):
        assert cli('export', vault, bad_id, root / 'bad', ok=False).returncode == 2
    assert not (root / 'bad').exists()
    assert cli('delete', vault, 1, 'confirm', ok=False).returncode == 2
    assert cli('info', vault, 1).stdout.startswith(first)
    assert cli('upload-write', vault, 1, 'bad', source, ok=False).returncode == 1
    assert cli('upload-write', vault, 'bad', 0, source, ok=False).returncode == 2
    return empty


def check_upload_fields(cli, root):
    staging = root / 'upload fields'
    cli('init', staging)
    digest = hashlib.sha256(b'').hexdigest()
    for raw in (digest.upper(), digest[:-1], digest + '0', digest[:-1] + 'g'):
        rejected = cli('upload-start', staging, '0', raw, 'empty', 'zero', ok=False)
        assert rejected.returncode == 1 and rejected.stderr.strip() == 'INVALID'
    assert cli('upload-start', staging, '000', digest, 'empty', 'zero').stdout == 'UPLOAD 1\n'
    cli('upload-cancel', staging, '0001')


def register_members(binary, data, users):
    server = Server(binary, data, members=users)
    admin, reader = Client(server.port), Client(server.port)
    try:
        auth(admin, 'alice', True)
        auth(reader, 'bob', True)
    finally:
        admin.close()
        reader.close()
        server.close()


def check_download_access(admin, reader, anonymous, payload):
    expect(anonymous, 'FILES', 'ERR login required')
    expect(anonymous, 'FILEGET 1 0', 'ERR login required')
    expect(reader, 'FILEHIDE 1 CONFIRM', 'ERR vault denied')
    expect(admin, 'FILEHIDE 1', 'ERR vault syntax')
    header, rows, cursor = page(reader, 'FILES')
    assert header == b'FILES' and len(rows) == 2 and cursor == 0
    reader.send(b'FILEGET 1 0\n')
    parts = reader.line().split()
    assert parts[:4] == [b'FILEDATA', b'1', b'0', b'768']
    assert base64.b64decode(parts[4]) == payload[:768]
    expect(reader, 'FILEGET 1 999999', 'ERR vault syntax')


def check_live_publication(cli, reader, vault, empty):
    # Local publishing does not require restarting the BBS or opening its account files.
    for i in range(3, 11):
        cli('import', vault, empty, f'file-{i}', 'more')
    _, rows, cursor = page(reader, 'FILES')
    assert len(rows) == 8 and cursor == 9
    assert len(page(reader, 'FILES 9')[1]) == 2


def check_download_contents(server, root, payload):
    count, digest = downloader.download(
        '127.0.0.1', server.port, 'bob', PASSWORD, 1, root / 'download.bin'
    )
    assert (
        count == len(payload)
        and digest == hashlib.sha256(payload).hexdigest()
        and (root / 'download.bin').read_bytes() == payload
    )
    downloader.download('127.0.0.1', server.port, 'bob', PASSWORD, 2, root / 'zero.bin')
    assert (root / 'zero.bin').stat().st_size == 0
    try:
        downloader.download('127.0.0.1', server.port, 'bob', PASSWORD, 1, root / 'download.bin')
    except ValueError:
        pass
    else:
        raise AssertionError('overwrote destination')


def check_busy_and_symlink_refusal(admin, reader, vault, source):
    import fcntl

    with (vault / 'index.dat').open('r+b') as f:
        fcntl.lockf(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        expect(admin, 'FILES', 'ERR vault busy')
        expect(admin, 'PING', 'PONG')
    blob = vault / '00000001.bin'
    blob.rename(vault / 'saved.bin')
    blob.symlink_to(source)
    try:
        expect(reader, 'FILEGET 1 0', 'ERR vault storage')
    finally:
        blob.unlink()
        (vault / 'saved.bin').rename(blob)


def check_same_size_corruption(server, root, vault, payload):
    blob = vault / '00000001.bin'
    blob.write_bytes(bytes([payload[0] ^ 1]) + payload[1:])
    try:
        try:
            downloader.download(
                '127.0.0.1', server.port, 'bob', PASSWORD, 1, root / 'same-size-bad.bin'
            )
        except ValueError as error:
            assert 'SHA-256' in str(error)
        else:
            raise AssertionError('same-size corruption accepted')
        assert not (root / 'same-size-bad.bin').exists()
    finally:
        blob.write_bytes(payload)


def check_hidden_file(admin, reader, vault, payload):
    expect(admin, 'FILEHIDE 1 CONFIRM', 'FILE HIDDEN 1')
    expect(reader, 'FILE 1', 'ERR no file')
    expect(reader, 'FILEGET 1 768', 'ERR no file')
    assert (vault / '00000001.bin').read_bytes() == payload
    expect(admin, 'FILEHIDE 1 CONFIRM', 'FILE HIDDEN 1')


def check_bilingual_telnet(binary, data, args, root):
    snapshot = {
        f: f.read_bytes()
        for f in root.iterdir()
        if f.is_file()
        and '-index.sqlite' not in f.name
        and (f.name.startswith('bbs') or f.name == 'users')
    }
    server = Server(binary, data, **args, menu=True, telnet=True, language='en')
    from test_telnet import Client as Telnet

    admin = Telnet(server.port)
    try:
        admin.until()
        admin.cmd('LOGIN alice', b'> ')
        admin.cmd(PASSWORD)
        assert b'File vault' in admin.cmd('VAULT') and b'file-10' in admin.cmd('+')
        assert b'File #2' in admin.cmd('FILE 2') and b'zero bytes' in admin.cmd('FILE 2')
        assert b'ZUPLOAD' in admin.cmd('HELP FILES')
        admin.cmd('LANG ja')
        assert 'ファイル保管庫'.encode() in admin.cmd('VAULT')
        assert 'ファイル #2'.encode() in admin.cmd('FILE 2')
        assert '専用クライアント'.encode() in admin.cmd('FILEGET 2 0')
        downloader.download('127.0.0.1', server.port, 'bob', PASSWORD, 2, root / 'telnet-zero.bin')
    finally:
        admin.close()
        server.close()
    # Language changes are saved on disconnect; content stores stay untouched.
    assert all(f.read_bytes() == v for f, v in snapshot.items() if f.name != 'users')
    assert (root / 'users').read_bytes().startswith(snapshot[root / 'users'])


def check_suspended_download(binary, data, args, root):
    server = Server(binary, data, **args)
    admin, reader = Client(server.port), Client(server.port)
    try:
        auth(admin, 'alice')
        auth(reader, 'bob')
        expect(admin, 'SUSPEND 2', 'SUSPENDED 2')
        try:
            downloader.download('127.0.0.1', server.port, 'bob', PASSWORD, 2, root / 'blocked.bin')
        except ValueError:
            pass
        else:
            raise AssertionError('suspended account downloaded')
        expect(admin, 'RESUME 2', 'RESUMED 2')
    finally:
        admin.close()
        reader.close()
        server.close()


def check_damaged_journal(binary, cli, vault, data, users):
    # Invalid journal data never gets silently repaired, and remains isolated from BBS stores.
    journal = vault / 'index.dat'
    saved = journal.read_bytes()
    journal.write_bytes(saved[:-1])
    cli('list', vault, ok=False)
    assert journal.read_bytes() == saved[:-1]
    result = subprocess.run(
        [binary, '--vault-dir', str(vault), '0', str(data), str(users)],
        capture_output=True,
        timeout=5,
    )
    assert result.returncode and b'vault:' in result.stderr
    journal.write_bytes(saved)


def check_damaged_blob(binary, data, args, root, vault):
    blob = vault / '00000002.bin'
    blob.write_bytes(b'corrupt')
    server = Server(binary, data, **args)
    admin = Client(server.port)
    try:
        auth(admin, 'alice')
        expect(admin, 'FILEGET 2 0', 'ERR vault storage')
        expect(admin, 'PING', 'PONG')
        try:
            downloader.download('127.0.0.1', server.port, 'alice', PASSWORD, 2, root / 'bad.bin')
        except ValueError:
            pass
        else:
            raise AssertionError('corrupt download accepted')
        assert not (root / 'bad.bin').exists()
    finally:
        admin.close()
        server.close()


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())

    def cli(*args, ok=True):
        result = subprocess.run(
            [ctl] + list(map(str, args)),
            capture_output=True,
            text=True,
            encoding='utf-8',
            timeout=15,
        )
        if ok:
            assert result.returncode == 0, (args, result.stdout, result.stderr)
        else:
            assert result.returncode != 0, (args, result.stdout)
        return result

    with tempfile.TemporaryDirectory(prefix='vault-') as d:
        root = pathlib.Path(d)
        vault = root / 'separate vault'
        data = root / 'bbs'
        users = root / 'users'
        admins = root / 'admins'
        cli('init', vault)
        cli('init', vault)
        source = root / 'source.bin'
        payload = bytes(range(256)) * 17 + b'\x00\xffend'
        source.write_bytes(payload)
        empty = check_cli_import_and_export(cli, root, vault, source, payload)
        check_upload_fields(cli, root)

        register_members(binary, data, users)
        admins.write_text('1\n')
        args = dict(members=users, admins=admins, vault=vault)
        server = Server(binary, data, **args)
        admin, reader, anonymous = Client(server.port), Client(server.port), Client(server.port)
        try:
            auth(admin, 'alice')
            auth(reader, 'bob')
            check_download_access(admin, reader, anonymous, payload)
            check_live_publication(cli, reader, vault, empty)
            check_download_contents(server, root, payload)
            if os.name == 'posix':
                check_busy_and_symlink_refusal(admin, reader, vault, source)
            check_same_size_corruption(server, root, vault, payload)
            check_hidden_file(admin, reader, vault, payload)
        finally:
            admin.close()
            reader.close()
            anonymous.close()
            server.close()

        check_bilingual_telnet(binary, data, args, root)
        print(
            'PASS: standalone import/export, binary SHA-256 download, empty files, live publication, member/admin permissions, hide/restart, bilingual menus and Telnet'
        )

        check_suspended_download(binary, data, args, root)
        check_damaged_journal(binary, cli, vault, data, users)
        check_damaged_blob(binary, data, args, root, vault)
        cli('import', vault, source, 'after-corruption', 'new record')
        print(
            'PASS: suspension, lock contention, no path traversal, exclusive outputs, corrupt data refusal and BBS isolation'
        )


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2])
