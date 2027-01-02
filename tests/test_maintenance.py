"""Offline archive safety, original preservation and real runtime round trips."""

from contextlib import closing, contextmanager
import shutil
import hashlib
import io
import json
import os
import sqlite3
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
from unittest.mock import patch

from connection_fixture import (
    connected_clients,
    read_peer_line,
    reconnect_client,
    stop_peer,
    tracked_connections,
)
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
import maintenance as tool


def hashes(root):
    return {
        p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in root.rglob('*')
        if p.is_file()
    }


def rejected(call):
    try:
        call()
    except (ValueError, OSError, tarfile.TarError, EOFError):
        return
    raise AssertionError('unsafe operation accepted')


def altered(source, target, mutate):
    with tarfile.open(source, 'r:gz') as incoming, tarfile.open(target, 'w:gz') as outgoing:
        for entry in incoming:
            content = incoming.extractfile(entry).read()
            entry, content = mutate(entry, content)
            entry.size = len(content)
            outgoing.addfile(entry, io.BytesIO(content))


def create_backup_source(workspace):
    root = workspace / 'source'
    root.mkdir()
    (root / 'board').write_bytes(b'RTBOARD4')
    (root / 'members').write_bytes(b'RTMEMB01')
    (root / 'members.mail').write_bytes(b'LNMAIL01')
    (root / 'private').mkdir()
    (root / 'private' / 'empty').mkdir()
    (root / 'private' / '日本語.bin').write_bytes(bytes(range(256)) * 12345)
    (root / 'launcher').write_bytes(b'#!/bin/sh\nexit 0\n')
    os.chmod(root / 'launcher', 0o700)
    return root


def check_exclusive_backup(root, archive, before):
    rejected(lambda: tool.backup(root, 'board', 'members', root / 'bad.tar.gz'))
    assert not (root / 'bad.tar.gz').exists()
    result = tool.backup(root, 'board', 'members', archive)
    assert result['files'] == 5 and hashes(root) == before
    assert (
        tool.inspect_archive(archive)['manifest']['files']['private/日本語.bin']['size']
        > tool.CHUNK
    )
    if os.name == 'posix':
        assert archive.stat().st_mode & 0o777 == 0o600
    rejected(lambda: tool.backup(root, 'board', 'members', archive))


def check_restore_and_compaction(workspace, root, archive, before):
    tool.restore(archive, workspace / 'restored')
    assert hashes(workspace / 'restored') == before
    assert (workspace / 'restored' / 'private' / 'empty').is_dir()
    if os.name == 'posix':
        assert (workspace / 'restored' / 'launcher').stat().st_mode & 0o777 == 0o700
        assert (workspace / 'restored' / 'private').stat().st_mode & 0o777 == 0o700
    rejected(lambda: tool.restore(archive, workspace / 'restored'))
    result = tool.restore(archive, workspace / 'compacted', compact=True)
    assert len(result['changes']) == 2 and hashes(root) == before


def run_maintenance_cli(args):
    return subprocess.run(
        [sys.executable, str(ROOT / 'scripts/maintenance.py')] + args,
        capture_output=True,
        text=True,
        timeout=30,
    )


def check_maintenance_cli(workspace, root, archive, before):
    for args in [
        [
            'backup',
            '--root',
            str(root),
            '--board',
            'board',
            '--members',
            'members',
            str(workspace / 'cli.tar.gz'),
        ],
        ['verify', str(archive)],
        ['restore', str(archive), str(workspace / 'cli-restored')],
        ['compact', str(archive), str(workspace / 'cli-compacted')],
    ]:
        cli = run_maintenance_cli(args)
        assert cli.returncode == 0, cli.stderr
        assert json.loads(cli.stdout)['operation'] == args[0]
        assert 'manifest' not in json.loads(cli.stdout)
    cli = run_maintenance_cli(['restore', str(archive), str(root)])
    assert cli.returncode == 1 and hashes(root) == before


def check_failed_compaction(workspace, root, archive, before):
    rejected(lambda: tool.restore(archive, workspace / 'bad-option', compact=True, keep_days=1))
    assert not (workspace / 'bad-option').exists()
    rejected(
        lambda: tool.restore(
            archive, workspace / 'bad-log', compact=True, log_paths=['../secret'], keep_days=1
        )
    )
    # Failed compaction leaves a conspicuous marker and keeps archive/original.
    rejected(
        lambda: tool.restore(
            archive, workspace / 'incomplete', compact=True, log_paths=['members'], keep_days=1
        )
    )
    assert (workspace / 'incomplete' / tool.INCOMPLETE).exists()
    rejected(
        lambda: tool.backup(workspace / 'incomplete', 'board', 'members', workspace / 'bad.tar.gz')
    )
    assert hashes(root) == before


def check_invalid_entries(workspace, archive):
    def corrupt(entry, data):
        return entry, data + b'corrupt' if entry.name == 'data/board' else data

    altered(archive, workspace / 'corrupt.tar.gz', corrupt)
    rejected(lambda: tool.restore(workspace / 'corrupt.tar.gz', workspace / 'bad-restore'))
    assert not (workspace / 'bad-restore').exists()

    def traverse(entry, data):
        if entry.name == 'data/board':
            entry.name = 'data/../escape'
        return entry, data

    altered(archive, workspace / 'traverse.tar.gz', traverse)
    rejected(lambda: tool.restore(workspace / 'traverse.tar.gz', workspace / 'traversed'))
    assert not (workspace / 'escape').exists()

    def link(entry, data):
        if entry.name == 'data/board':
            entry.type = tarfile.SYMTYPE
            entry.linkname = '/etc/passwd'
        return entry, data

    altered(archive, workspace / 'link.tar.gz', link)
    rejected(lambda: tool.inspect_archive(workspace / 'link.tar.gz'))

    def duplicate(entry, data):
        if entry.name == 'data/members':
            entry.name = 'data/board'
        return entry, data

    altered(archive, workspace / 'duplicate.tar.gz', duplicate)
    rejected(lambda: tool.inspect_archive(workspace / 'duplicate.tar.gz'))


def check_archive_integrity(workspace, archive):
    raw = archive.read_bytes()
    for name, data in [
        ('truncated', raw[:-5]),
        ('crc', raw[:-8] + bytes([raw[-8] ^ 1]) + raw[-7:]),
    ]:
        bad = workspace / (name + '.tar.gz')
        bad.write_bytes(data)
        rejected(lambda: tool.inspect_archive(bad))


@contextmanager
def locked_members(root):
    # The daemon's fcntl / Windows byte-range lock must be respected.
    process = subprocess.Popen(
        [
            sys.executable,
            '-c',
            'import sys,pathlib;sys.path.insert(0,sys.argv[1]);import notes_compact;'
            'c=notes_compact.locked(pathlib.Path(sys.argv[2]));c.__enter__();'
            'print("LOCKED",flush=True);sys.stdin.readline();c.__exit__(None,None,None)',
            str(ROOT / 'scripts'),
            str(root / 'members'),
        ],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    )
    with closing(process.stdout), closing(process.stdin):
        try:
            line = read_peer_line(process.stdout, timeout=30)
        except BaseException:
            stop_peer(process, terminate_first=False)
            raise
        try:
            assert line.strip() == 'LOCKED', line
            yield
        finally:
            try:
                process.communicate('\n', timeout=10)
            except BaseException:
                if process.poll() is None:
                    stop_peer(process, terminate_first=False)
                raise
        assert process.returncode == 0, ('lock holder', process.returncode)


def check_busy_source(workspace, root):
    with locked_members(root):
        rejected(lambda: tool.backup(root, 'board', 'members', workspace / 'busy.tar.gz'))
        assert not (workspace / 'busy.tar.gz').exists()


def check_source_changed_during_backup(workspace, root):
    # A file written after it was copied cannot produce a successful backup.
    original_add = tarfile.TarFile.addfile

    def changed(archive_obj, entry, fileobj=None):
        original_add(archive_obj, entry, fileobj)
        if entry.name == 'data/board':
            (root / 'board').write_bytes(b'RTBOARD4changed')

    with patch.object(tarfile.TarFile, 'addfile', changed):
        rejected(lambda: tool.backup(root, 'board', 'members', workspace / 'changed.tar.gz'))
    assert not (workspace / 'changed.tar.gz').exists()
    (root / 'board').write_bytes(b'RTBOARD4')


def check_source_links(workspace, root):
    if os.name == 'posix':
        (root / 'alias').symlink_to(root / 'board')
        rejected(lambda: tool.backup(root, 'board', 'members', workspace / 'symlink.tar.gz'))
        (root / 'alias').unlink()
    os.link(root / 'board', root / 'hardlink')
    rejected(lambda: tool.backup(root, 'board', 'members', workspace / 'hardlink.tar.gz'))


def unit():
    with tempfile.TemporaryDirectory(prefix='maintenance-unit-') as directory:
        workspace = Path(directory)
        root = create_backup_source(workspace)
        archive = workspace / 'backup.tar.gz'
        before = hashes(root)
        check_exclusive_backup(root, archive, before)
        check_restore_and_compaction(workspace, root, archive, before)
        check_maintenance_cli(workspace, root, archive, before)
        check_failed_compaction(workspace, root, archive, before)

        check_invalid_entries(workspace, archive)
        check_archive_integrity(workspace, archive)
        check_busy_source(workspace, root)
        check_source_changed_during_backup(workspace, root)
        check_source_links(workspace, root)
        print(
            'PASS maintenance: hashes, corruption/truncation/CRC, traversal, links, locks, changed source, exclusive output, copy-only failures'
        )


def seed_public_download(workspace, root, ctl, vault):
    source = workspace / 'public.txt'
    source.write_bytes(b'public download\r\n')
    subprocess.run(
        [ctl, 'import', str(vault), str(source), 'public.txt', 'description'],
        check=True,
        capture_output=True,
    )
    (root / 'empty-spool').mkdir()
    (root / 'banner.txt').write_text('Liner notes\n')
    return source


def check_exclusive_backup_lock(binary, root, archive):
    original_add = tarfile.TarFile.addfile
    attempted = []

    def restart_during_backup(archive_obj, entry, fileobj=None):
        original_add(archive_obj, entry, fileobj)
        if not attempted:
            attempted.append(True)
            blocked = subprocess.run(
                [binary, '0', str(root / 'notes'), str(root / 'members')],
                capture_output=True,
                timeout=10,
            )
            assert (
                blocked.returncode != 0 and b'members: cannot open/lock/validate' in blocked.stderr
            )

    with patch.object(tarfile.TarFile, 'addfile', restart_during_backup):
        tool.backup(root, 'notes', 'members', archive)
    assert attempted


def check_restored_copies(archive, workspace, root, before):
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    tool.restore(archive, workspace / 'restored')
    assert hashes(workspace / 'restored') == before
    result = tool.restore(
        archive,
        workspace / 'compacted',
        compact=True,
        log_paths=['members.userlog', 'notes.activity', 'notes.boardaccess'],
        keep_days=90,
    )
    assert (
        len([c for c in result['changes'] if c.get('operation') != 'drop-rebuildable-index']) == 5
    )
    assert b'deleted mail secret' not in (workspace / 'compacted' / 'members.mail').read_bytes()
    assert any(item.get('saved_bytes', 0) > 0 for item in result['changes'])
    assert hashes(root) == before and hashlib.sha256(archive.read_bytes()).hexdigest() == digest


def compact_all_stores(workspace, memberctl, ctl, archive, labels):
    helpers = workspace / 'helpers'
    helpers.mkdir()
    for name, helper_source in [('memberctl', memberctl), ('vaultctl', ctl)]:
        shutil.copy2(helper_source, helpers / (name + ('.exe' if os.name == 'nt' else '')))
    tool.restore(
        archive,
        workspace / 'all-compacted',
        compact=True,
        all_stores=True,
        tools_dir=helpers,
        log_paths=['members.userlog', 'notes.activity', 'notes.boardaccess'],
        keep_days=90,
    )
    labels.append('all-compacted')


def check_restored_files(target, source, ident, payload):
    assert (target / 'empty-spool').is_dir()
    assert (target / 'vault' / '00000001.bin').read_bytes() == source.read_bytes()
    assert (target / 'members.mailfiles' / f'{ident:08}.bin').read_bytes() == payload


def start_live_server(binary, where, admin=True):
    from test_board import Server

    return Server(
        binary,
        where / 'notes',
        members=where / 'members',
        vault=where / 'vault',
        admins=where / 'admins' if admin else None,
    )


def login_accounts(alice, bob, admin):
    from test_members import auth

    auth(alice, 'alice')
    auth(bob, 'bob')
    auth(admin, 'admin')


def register_accounts(binary, root):
    from member_fixture import seed_admin_station

    seed_admin_station(
        start_live_server(binary, root, False), root / 'admins', ('admin', 'alice', 'bob')
    )


@contextmanager
def live_accounts(binary, root):
    from test_runtime import Client

    with (
        closing(start_live_server(binary, root)) as server,
        connected_clients(Client, server.port, 3) as clients,
    ):
        login_accounts(*clients)
        yield server, clients


def prepare_moved_thread_and_profile(alice, admin):
    from test_board import post
    from test_stage58 import cmd

    assert post(alice, 'original', 'original body') == 1
    assert post(alice, 'reply', 'reply body', 1) == 2
    assert cmd(admin, 'BOARDSET 2|1|all|member|Moved|guide') == b'BOARD UPDATED 2'
    assert cmd(admin, 'MOVE 1 2 CONFIRM') == b'THREAD MOVED 1 2'
    assert cmd(alice, 'BOARD 2').startswith(b'BOARD 2')
    assert post(alice, 'after move', 'moved reply', 2) == 3
    assert cmd(alice, 'PROFILESET REALNAME Private Person') == b'PROFILE SAVED'
    assert cmd(alice, 'GROUP 2 100') == b'ERR admin required'
    assert cmd(admin, 'GROUP 2 100').startswith(b'RIGHTS 2')


def prepare_mail_history(alice, connector, payload):
    from test_mail import send
    from test_stage58 import cmd

    ident = connector.begin(
        len(payload), hashlib.sha256(payload).hexdigest(), 'private.bin', 'private'
    )
    connector.write(ident, 0, payload)
    connector.finish(ident)
    assert cmd(alice, 'MAIL SEND bob attachment').startswith(b'MAIL EDIT')
    assert cmd(alice, f'/ATTACH {ident}').startswith(b'MAIL ATTACHMENT')
    alice.send(b'private mail body\n.\n')
    assert alice.line() == b'MAIL SENT 1'
    assert send(alice, 'bob', 'deleted', 'deleted mail secret') == 2
    assert cmd(alice, 'MAIL DELETE 2').startswith(b'MAIL DELETE CONFIRM')
    assert cmd(alice, 'Y') == b'MAIL DELETED 2'
    assert cmd(alice, 'MAIL SEND bob draft').startswith(b'MAIL EDIT')
    alice.send(b'draft body\n')
    assert cmd(alice, '/SAVE') == b'MAIL DRAFT SAVED'
    assert cmd(alice, 'MAIL 0') == b'MAIL CLOSED'
    return ident


def prepare_live_data(binary, root, workspace, payload):
    from test_runtime import Client
    from test_members import auth, PASSWORD
    from transfer_connectors import MailConnector

    with live_accounts(binary, root) as (server, clients):
        alice, _, admin = clients
        prepare_moved_thread_and_profile(alice, admin)
        alice = reconnect_client(clients, alice, Client, server.port)
        auth(alice, 'alice')
        with closing(MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)) as connector:
            ident = prepare_mail_history(alice, connector, payload)
            rejected(lambda: tool.backup(root, 'notes', 'members', workspace / 'busy.tar.gz'))
            assert not (workspace / 'busy.tar.gz').exists()
    return ident


def check_restored_messages_and_profile(alice, bob, admin):
    from test_board import post, read
    from test_mail import read as mail_read
    from test_stage58 import cmd, rows

    assert cmd(alice, 'BOARD 2').startswith(b'BOARD 2')
    assert read(alice, 1)[2] == 'original body\r\n'
    assert read(alice, 3)[0] == 2
    assert post(alice, 'new', 'still monotonic', 3) == 4
    assert b'private mail body' in mail_read(bob, 1)
    assert mail_read(bob, 2) == b'MAIL ERROR unavailable'
    assert cmd(alice, 'MAIL RESUME').startswith(b'MAIL DRAFT')
    assert cmd(alice, '.') == b'MAIL SENT 3'
    assert b'Private Person' not in b'\n'.join(rows(bob, 'PROFILEID 2', b'END PROFILE'))
    assert b'Private Person' in b'\n'.join(rows(alice, 'PROFILEID 2', b'END PROFILE'))
    assert any(x.startswith(b'2 ') for x in rows(admin, 'PROFILEFIND GROUP 100'))


def check_restored_attachments(sender, recipient, sysop, ident, payload):
    from transfer_connectors import RemoteError

    assert recipient.read(ident, 0) == payload
    try:
        sysop.read(ident, 0)
    except RemoteError:
        pass
    else:
        raise AssertionError('SYSOP gained private attachment access')
    new_id = sender.begin(0, hashlib.sha256(b'').hexdigest(), 'new.bin', '')
    assert new_id > ident


def check_live_restore(binary, target, ident, payload):
    from test_members import PASSWORD
    from transfer_connectors import MailConnector

    with live_accounts(binary, target) as (server, clients):
        check_restored_messages_and_profile(*clients)
        with tracked_connections() as track:
            sender, recipient, sysop = [
                track(MailConnector('127.0.0.1', server.port, name, PASSWORD))
                for name in ('alice', 'bob', 'admin')
            ]
            check_restored_attachments(sender, recipient, sysop, ident, payload)


def integration(binary, ctl, memberctl=None):
    binary, ctl = str(Path(binary).resolve()), str(Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='maintenance-runtime-') as directory:
        workspace = Path(directory)
        root = workspace / 'live'
        root.mkdir()
        vault = root / 'vault'
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        payload = b'private attachment\0\xff' * 20
        source = seed_public_download(workspace, root, ctl, vault)

        register_accounts(binary, root)
        ident = prepare_live_data(binary, root, workspace, payload)
        before = hashes(root)
        archive = workspace / 'backup.tar.gz'
        check_exclusive_backup_lock(binary, root, archive)
        check_restored_copies(archive, workspace, root, before)
        labels = ['restored', 'compacted']
        if memberctl:
            compact_all_stores(workspace, memberctl, ctl, archive, labels)
        for label in labels:
            target = workspace / label
            check_restored_files(target, source, ident, payload)
            check_live_restore(binary, target, ident, payload)
        assert hashes(root) == before
        print(
            'PASS maintenance runtime: restore + compact restart, moved replies, monotonic IDs, deleted mail, draft, group100, private profile/attachment, public vault, original unchanged'
        )


def sqlite_probe():
    with tempfile.TemporaryDirectory(prefix='maintenance-sql-probe-') as tmp:
        p = Path(tmp)
        root = p / 'source'
        root.mkdir()
        (root / 'board').write_bytes(b'RTBOARD4')
        (root / 'members').write_bytes(b'RTMEMB01')
        db = sqlite3.connect(root / 'extra.sqlite')
        db.execute('PRAGMA journal_mode=WAL')
        db.execute('CREATE TABLE data(value)')
        db.commit()
        db.close()
        before = hashes(root)
        tool.backup(root, 'board', 'members', p / 'closed.tar.gz')
        assert hashes(root) == before
        # Detect storage_meta even if the schema exists only in the WAL, and
        # do not mutate the source SHM while inspecting it.
        db = sqlite3.connect(root / 'authoritative.sqlite')
        db.execute('PRAGMA journal_mode=WAL')
        db.execute('CREATE TABLE storage_meta(version)')
        db.commit()
        try:
            before = hashes(root)
            rejected(lambda: tool.backup(root, 'board', 'members', p / 'unsafe.tar.gz'))
            assert hashes(root) == before
            assert not (p / 'unsafe.tar.gz').exists()
        finally:
            db.close()
    print(
        'PASS SQLite backup probe: closed WAL source unchanged; authoritative WAL detected without source SHM mutation'
    )


if __name__ == '__main__':
    sqlite_probe()
    unit()
    if len(sys.argv) > 1:
        integration(*sys.argv[1:])
