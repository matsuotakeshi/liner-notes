"""Durable staged uploads through the independent CLI and live BBS reader."""

import hashlib
import os
import pathlib
import struct
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_notes import page
from test_vault import downloader, PASSWORD
from test_telnet import Client as Telnet
from vault_fixture import vault_cli


def reserve(cli, vault, payload, name='staged.bin', hash_=None):
    return int(
        cli(
            'upload-start',
            vault,
            len(payload),
            hash_ or hashlib.sha256(payload).hexdigest(),
            name,
            'staged description',
        ).split()[1]
    )


def register_and_snapshot(binary, data, users, root):
    server = Server(binary, data, members=users)
    client = Client(server.port)
    try:
        auth(client, 'alice', True)
    finally:
        client.close()
        server.close()
    stores = {
        f: f.read_bytes()
        for f in root.iterdir()
        if f.is_file()
        and '-index.sqlite' not in f.name
        and (f.name.startswith('bbs') or f.name == 'users')
    }
    return stores


def check_staged_chunks(client, cli, vault, payload, chunk):
    ident = reserve(cli, vault, payload, '日本語.bin')
    assert page(client, 'FILES')[1] == [] and not page(client, 'FILESEARCH 日本語')[1]
    journal = vault / 'index.dat'
    reservation = journal.read_bytes()
    cli('upload-finish', vault, ident, ok=False)
    assert journal.read_bytes() == reservation
    chunk.write_bytes(payload[:700])
    assert 'RECEIVED 700' in cli('upload-write', vault, ident, 0, chunk)
    assert 'ACTIVE 700' in cli('upload-status', vault, ident)
    assert 'RECEIVED 700' in cli('upload-write', vault, ident, 0, chunk)
    chunk.write_bytes(b'x')
    cli('upload-write', vault, ident, 0, chunk, ok=False)
    cli('upload-write', vault, ident, 701, chunk, ok=False)
    chunk.write_bytes(b'x' * 769)
    cli('upload-write', vault, ident, 700, chunk, ok=False)
    for offset in range(700, len(payload), 768):
        chunk.write_bytes(payload[offset : offset + 768])
        cli('upload-write', vault, ident, offset, chunk)
    assert journal.read_bytes() == reservation  # chunks do not exhaust history
    assert page(client, 'FILES')[1] == []
    return ident, journal


def check_publication_retry(client, server, cli, vault, ident, journal, root, payload):
    # Simulate restart after link+unlink, before publication record.
    part = vault / f'{ident:08d}.part'
    blob = vault / f'{ident:08d}.bin'
    os.link(part, blob)
    part.unlink()
    assert page(client, 'FILES')[1] == []
    cli('upload-finish', vault, ident)
    committed = journal.read_bytes()
    cli('upload-finish', vault, ident)
    assert journal.read_bytes() == committed
    assert 'COMMITTED' in cli('upload-status', vault, ident)
    assert len(page(client, 'FILES')[1]) == 1
    downloader.download('127.0.0.1', server.port, 'alice', PASSWORD, ident, root / 'download')
    assert (root / 'download').read_bytes() == payload
    cli('upload-cancel', vault, ident, ok=False)
    assert blob.read_bytes() == payload


def check_hash_failure_and_cancellation(cli, vault, chunk, journal):
    bad = reserve(cli, vault, b'abc', hash_='0' * 64)
    chunk.write_bytes(b'abc')
    cli('upload-write', vault, bad, 0, chunk)
    cli('upload-finish', vault, bad, ok=False)
    assert not (vault / f'{bad:08d}.bin').exists()
    cli('upload-cancel', vault, bad)
    cancelled = journal.read_bytes()
    cli('upload-cancel', vault, bad)
    assert journal.read_bytes() == cancelled
    assert not (vault / f'{bad:08d}.part').exists() and 'CANCELLED' in cli(
        'upload-status', vault, bad
    )


def check_empty_upload(cli, vault):
    zero = reserve(cli, vault, b'', 'empty')
    cli('upload-finish', vault, zero)
    assert (vault / f'{zero:08d}.bin').stat().st_size == 0


def check_bilingual_audit(binary, data, args):
    server = Server(binary, data, **args, menu=True, telnet=True, language='en')
    client = Telnet(server.port)
    try:
        client.until()
        client.cmd('LOGIN alice', b'> ')
        client.cmd(PASSWORD)
        client.cmd('PAGER OFF')
        assert b'Upload reserved' in client.cmd('FILEAUDIT')
        assert b'Upload published' in client.cmd('+')
        client.cmd('LANG ja')
        assert 'アップロード予約'.encode() in client.cmd('FILEAUDIT')
    finally:
        client.close()
        server.close()


def check_reservation_quota(cli, root, chunk):
    # Quota includes reservations AND orphan numbered files; cancellation releases reservation.
    quota = root / 'quota'
    cli('init', quota)
    (quota / 'limits.conf').write_text('max_bytes=268435456\n')
    with (quota / '00000050.bin').open('wb') as f:
        f.truncate(240 * 1024 * 1024)
    reservation_id = int(
        cli('upload-start', quota, 16 * 1024 * 1024, '0' * 64, 'reserved', '').split()[1]
    )
    assert reservation_id == 51
    cli('upload-start', quota, 1, '0' * 64, 'over', '', ok=False)
    chunk.write_bytes(b'x')
    cli('import', quota, chunk, 'over', '', ok=False)
    cli('upload-cancel', quota, reservation_id)
    cli('import', quota, chunk, 'fits', '')
    assert (quota / '00000050.bin').stat().st_size == 240 * 1024 * 1024


def check_two_link_recovery(cli, vault, chunk):
    # Both hard links can remain after interruption; finish removes only staging.
    two = reserve(cli, vault, b'abc')
    chunk.write_bytes(b'abc')
    cli('upload-write', vault, two, 0, chunk)
    os.link(vault / f'{two:08d}.part', vault / f'{two:08d}.bin')
    cli('upload-finish', vault, two)
    assert not (vault / f'{two:08d}.part').exists()


def check_staging_symlink(cli, root, vault, chunk):
    symlink = reserve(cli, vault, b'x')
    target = root / 'do-not-change'
    target.write_bytes(b'x')
    staging = vault / f'{symlink:08d}.part'
    staging.symlink_to(target)
    chunk.write_bytes(b'x')
    cli('upload-write', vault, symlink, 0, chunk, ok=False)
    cli('upload-finish', vault, symlink, ok=False)
    cli('upload-cancel', vault, symlink, ok=False)
    assert target.read_bytes() == b'x'
    staging.unlink()
    cli('upload-cancel', vault, symlink)


def check_posix_staging_failures(cli, root, vault, chunk):
    import fault_io as resource
    import signal

    check_staging_symlink(cli, root, vault, chunk)
    # OS-level partial journal write: do not acknowledge or silently repair.
    short = reserve(cli, vault, b'')
    journal = vault / 'index.dat'
    before = journal.read_bytes()

    def limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (len(before) + 32, len(before) + 32))

    cli('upload-finish', vault, short, ok=False, preexec_fn=limit)
    assert journal.stat().st_size == len(before) + 32
    damaged = journal.read_bytes()
    cli('list', vault, ok=False)
    assert journal.read_bytes() == damaged
    journal.write_bytes(before)  # Restore ONLY this synthetic test fixture.
    cli('upload-finish', vault, short)


def check_reserved_journal_slot(cli, root, chunk):
    # Reserve the completion record even when other metadata fills the journal.
    bounded = root / 'bounded'
    cli('init', bounded)
    chunk.write_bytes(b'x')
    cli('import', bounded, chunk, 'file', '')
    pending = reserve(cli, bounded, b'')
    cli('category', bounded, 1, 'a')
    cli('category', bounded, 1, 'b')
    journal = bounded / 'index.dat'
    saved = journal.read_bytes()
    record = bytearray(saved[-640:])
    with journal.open('ab') as f:
        for i in range(4, 9999):
            record[20:24] = struct.pack('<I', 1)
            record[104:153] = (b'a' if i % 2 == 0 else b'b') + b'\0' * 48
            record[608:] = hashlib.sha256(record[:608]).digest()
            f.write(record)
    before = journal.read_bytes()
    cli('category', bounded, 1, 'blocked', ok=False)
    cli('import', bounded, chunk, 'blocked', '', ok=False)
    cli('upload-start', bounded, 0, hashlib.sha256(b'').hexdigest(), 'blocked', '', ok=False)
    assert journal.read_bytes() == before
    cli('upload-finish', bounded, pending)
    assert journal.stat().st_size == 8 + 10000 * 640
    cli('upload-finish', bounded, pending)
    journal.write_bytes(before)
    (bounded / f'{pending:08d}.bin').unlink()  # alternate crash-free cancellation fixture
    cli('upload-cancel', bounded, pending)
    assert journal.stat().st_size == 8 + 10000 * 640


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())

    cli = vault_cli(ctl, timeout=20)

    with tempfile.TemporaryDirectory(prefix='vault-upload-') as directory:
        root = pathlib.Path(directory)
        vault = root / 'vault'
        cli('init', vault)
        data = root / 'bbs'
        users = root / 'users'
        admins = root / 'admins'
        admins.write_text('1\n')
        stores = register_and_snapshot(binary, data, users, root)
        args = dict(members=users, admins=admins, vault=vault)
        server = Server(binary, data, **args)
        client = Client(server.port)
        payload = bytes(range(256)) * 7 + b'\xff\0end'
        chunk = root / 'chunk'
        try:
            auth(client, 'alice')
            ident, journal = check_staged_chunks(client, cli, vault, payload, chunk)
            check_publication_retry(client, server, cli, vault, ident, journal, root, payload)
            check_hash_failure_and_cancellation(cli, vault, chunk, journal)
            check_empty_upload(cli, vault)
        finally:
            client.close()
            server.close()
        assert all(f.read_bytes() == content for f, content in stores.items())
        check_bilingual_audit(binary, data, args)
        print(
            'PASS: staged files remain private, retry/resume, no overwrite, hash rejection, empty files, durable publication/cancellation, bilingual audit and live BBS download'
        )

        check_reservation_quota(cli, root, chunk)

        check_two_link_recovery(cli, vault, chunk)
        if os.name == 'posix':
            check_posix_staging_failures(cli, root, vault, chunk)
        print(
            'PASS: reservation quota shared with import, cancel release and interrupted link recovery'
        )
        if os.name == 'posix':
            print('PASS: no-follow staging and POSIX partial-journal failure')

        check_reserved_journal_slot(cli, root, chunk)
        print(
            'PASS: active uploads retain a final journal slot for commit or cancellation at the history limit'
        )


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2])
