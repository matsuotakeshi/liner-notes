"""16 KiB bodies, durable drafts and copy-only offline compaction."""

import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
from runtime_startup_fixture import probe_startup
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_talk import command
from test_mail import send, read as mail_read
from test_preview import preview, screen, MORE
from test_draft_edit import lines
from test_telnet import Client as Telnet


def large_body():
    body = '\n'.join(['x' * 1022] * 15 + ['y' * 1013 + 'END-LARGE'])
    expected = body.replace('\n', '\r\n') + '\r\n'
    assert len(expected) == 16384
    return body, expected


def check_large_article_and_preview(alice, body, expected):
    assert post(alice, 'short', 'short') == 1
    assert post(alice, 'large', body, 1) == 2
    assert read(alice, 2) == (1, 'large', expected)
    command(alice, 'POST draft', b'EDIT')
    alice.send((body + '\n').encode())
    assert preview(alice)[2] == expected.encode()
    assert preview(alice)[2] == expected.encode()
    command(alice, '/SAVE', b'DRAFT STORED')
    command(alice, '/CANCEL', b'CANCELLED')


def prepare_mail_and_stale_draft(alice, bob, body, expected):
    assert send(alice, 'bob', 'large-mail', body) == 1
    assert expected.replace("\r\n", "\n").rstrip("\n").encode() in mail_read(bob, 1)
    command(alice, 'MAIL SEND bob saved-large', b'MAIL EDIT')
    alice.send((body + '\n').encode())
    command(alice, '/SAVE', b'MAIL DRAFT SAVED')
    command(alice, 'MAIL RESUME', b'MAIL DRAFT')
    assert preview(alice)[2] == expected.encode()
    command(alice, '/CANCEL', b'CANCELLED')
    assert send(alice, 'bob', 'erase-this', 'deleted-secret-payload') == 2
    command(bob, 'MAIL REPLY 2', b'MAIL EDIT')
    bob.send(b'kept reply\n.\n')
    bob.expect(b'MAIL SENT 3')
    command(bob, 'MAIL REPLY 2', b'MAIL EDIT')
    bob.send(b'stale reply draft\n')
    command(bob, '/SAVE', b'MAIL DRAFT SAVED')
    command(alice, 'MAIL DELETE 2', b'MAIL DELETE CONFIRM')
    command(alice, 'Y', b'MAIL DELETED 2')


def check_busy_files(compact, data, mail, root):
    for kind, path in (('board', data), ('mail', mail)):
        compact(kind, path, root / (kind + '-busy'), False)
        assert not (root / (kind + '-busy')).exists()


def check_blank_lines(alice):
    command(alice, 'MAIL 0', b'MAIL CLOSED')
    command(alice, 'POST blank-lines', b'EDIT')
    alice.send(b'\n' * 8192)
    assert len(lines(alice)[1]) == 8192
    command(alice, '/CANCEL', b'CANCELLED')


def check_truncated_records(binary, data, users, mail):
    # Runtime must reject truncated extended records without repairing them.
    for path in (data, users, mail):
        original = path.read_bytes()
        path.write_bytes(original[:-1])
        rejected = probe_startup(binary, data, users)
        assert rejected.returncode and path.read_bytes() == original[:-1]
        path.write_bytes(original)


def compact_copy(root, original_dir, data, mail, compact):
    before = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in original_dir.iterdir()}
    for kind, path in (('board', data), ('mail', mail)):
        report = compact(kind, path, root / (kind + '.new'))
        assert report['saved_bytes'] > 0 and report['source_sha256'] == before[path.name]
        assert (
            report['output_sha256']
            == hashlib.sha256((root / (kind + '.new')).read_bytes()).hexdigest()
        )
        assert compact(kind, path)['output_sha256'] == report['output_sha256']
        assert compact(kind, root / (kind + '.new'))['output_sha256'] == report['output_sha256']
        compact(kind, path, root / (kind + '.new'), False)
        damaged = root / (kind + '.bad')
        damaged.write_bytes(path.read_bytes()[:-1])
        compact(kind, damaged, root / (kind + '.failed'), False)
        assert not (root / (kind + '.failed')).exists()
    assert b'deleted-secret-payload' not in (root / 'mail.new').read_bytes()
    assert before == {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in original_dir.iterdir()}
    compacted = root / 'compacted'
    shutil.copytree(original_dir, compacted)
    shutil.copyfile(root / 'board.new', compacted / 'board')
    shutil.copyfile(root / 'mail.new', compacted / 'users.mail')
    return compacted


def check_compacted_data(binary, compacted, expected):
    server = Server(binary, compacted / 'board', members=compacted / 'users')
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in ((alice, 'alice'), (bob, 'bob'), (carol, 'carol')):
            auth(client, name)
        assert read(alice, 2) == (1, 'large', expected)
        assert expected.replace("\r\n", "\n").rstrip("\n").encode() in mail_read(bob, 1)
        assert b'MAIL ERROR unavailable' == mail_read(carol, 1)
        assert b'MAIL ERROR unavailable' == mail_read(bob, 2)
        assert b'REPLY 2' in mail_read(alice, 3)
        command(bob, 'MAIL RESUME', b'MAIL ERROR unavailable')
        command(alice, 'MAIL RESUME', b'MAIL DRAFT')
        assert preview(alice)[2] == expected.encode()
        command(alice, '/CANCEL', b'CANCELLED')
        command(alice, 'MAIL 0', b'MAIL CLOSED')
        command(alice, 'RESUME', b'DRAFT RESUMED')
        assert preview(alice)[2] == expected.encode()
        command(alice, '/CANCEL', b'CANCELLED')
        assert post(alice, 'after compact', 'more', 2) == 3
        assert send(alice, 'bob', 'after compact', 'more') == 4
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def check_telnet_paging(binary, compacted):
    server = Server(binary, compacted / 'board', members=compacted / 'users', menu=True, telnet=True, language='en')
    alice = Telnet(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        alice.cmd('PAGER OFF')
        assert b'END-LARGE' in alice.cmd('READ 2')
        assert b'END-LARGE' in alice.cmd('MAIL READ 1', b'0 exit)> ')
        alice.cmd('MAIL 0')
        alice.cmd('PAGER ON')
        out, marker = screen(alice, 'READ 2')
        pages = 0
        while marker == MORE:
            more, marker = screen(alice, '')
            out += more
            pages += 1
            assert pages < 100
        assert pages > 0 and b'END-LARGE' in out
        alice.cmd('PAGER OFF')
        alice.cmd('LANG ja')
        assert b'END-LARGE' in alice.cmd('READ 2')
    finally:
        alice.close()
        server.close()


def write_until_limit(alice, body, kind):
    auth(alice, 'alice')
    command(
        alice,
        'MAIL SEND bob fail'
        if kind == 'mail'
        else 'RESUME'
        if kind == 'draft'
        else 'POST fail',
        b'MAIL EDIT'
        if kind == 'mail'
        else b'DRAFT RESUMED'
        if kind == 'draft'
        else b'EDIT',
    )
    if kind != 'draft':
        alice.send((body + '\n').encode())
    command(
        alice,
        '/SAVE' if kind == 'draft' else '.',
        b'ERR member storage unavailable'
        if kind == 'draft'
        else b'MAIL ERROR storage'
        if kind == 'mail'
        else b'ERR storage uncertain',
    )


def check_partial_writes(binary, original_dir, root, body):
    import fault_io as resource
    import signal

    for kind, target in [('board', 'board'), ('mail', 'users.mail'), ('draft', 'users')]:
        limited = root / ('limited-' + kind)
        shutil.copytree(original_dir, limited)
        path = limited / target
        limit = path.stat().st_size + 100

        def constrain():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

        server = Server(
            binary,
            limited / 'board',
            members=limited / 'users',
            preexec_fn=constrain,
            options=["--user-log", "-"],
        )
        alice = Client(server.port)
        try:
            write_until_limit(alice, body, kind)
        finally:
            alice.close()
            server.close()
        damaged = path.read_bytes()
        assert len(damaged) == limit
        failed = probe_startup(binary, limited / 'board', limited / 'users')
        assert failed.returncode and path.read_bytes() == damaged


def check_legacy_upgrade(root, tool, compact, binary, body):
    # Upgrade old small-board formats without changing their article IDs.
    legacy = root / 'legacy'
    row = bytearray(1120)
    row[:16] = (
        (1).to_bytes(4, 'little')
        + bytes(4)
        + (1).to_bytes(4, 'little')
        + (3).to_bytes(4, 'little')
    )
    row[16] = 65
    row[96:99] = b'x\r\n'
    sys.path.insert(0, str(tool.parent))
    from notes_compact import sealed

    legacy.write_bytes(b'RTBOARD1' + sealed(row))
    compact('board', legacy, root / 'upgraded')
    server = Server(binary, root / 'upgraded')
    alice = Client(server.port)
    try:
        assert read(alice, 1) == (0, 'A', 'x\r\n')
        assert post(alice, 'long', body) == 2
    finally:
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    tool = pathlib.Path(__file__).resolve().parents[1] / 'scripts/notes_compact.py'

    def compact(kind, source, target=None, okay=True):
        result = subprocess.run(
            [sys.executable, str(tool), kind, str(source), str(target) if target else '--check'],
            capture_output=True,
            text=True,
        )
        assert (result.returncode == 0) == okay, (result.stdout, result.stderr)
        return json.loads(result.stdout) if okay else None

    body, expected = large_body()
    with tempfile.TemporaryDirectory(prefix='large-content-') as directory:
        root = pathlib.Path(directory)
        original_dir = root / 'original'
        original_dir.mkdir()
        data = original_dir / 'board'
        users = original_dir / 'users'
        mail = original_dir / 'users.mail'
        server = Server(binary, data, members=users)
        alice, bob, carol = [Client(server.port) for _ in range(3)]
        try:
            for client, name in ((alice, 'alice'), (bob, 'bob'), (carol, 'carol')):
                auth(client, name, True)
            check_large_article_and_preview(alice, body, expected)
            prepare_mail_and_stale_draft(alice, bob, body, expected)
            check_busy_files(compact, data, mail, root)
            check_blank_lines(alice)
        finally:
            alice.close()
            bob.close()
            carol.close()
            server.close()
        check_truncated_records(binary, data, users, mail)
        compacted = compact_copy(root, original_dir, data, mail, compact)
        check_compacted_data(binary, compacted, expected)
        check_telnet_paging(binary, compacted)
        compact('board', compacted / 'board')
        compact('mail', compacted / 'users.mail')
        if os.name == 'posix':
            check_partial_writes(binary, original_dir, root, body)
        check_legacy_upgrade(root, tool, compact, binary, body)
    print(
        'PASS: 16 KiB article/mail/drafts, exact boundaries and 8192-line listing; raw/JP/EN Telnet paging; compact copy/restart/replies/privacy/deleted body removal; locks/collision/corruption/source invariance and legacy upgrade; POSIX partial-write rejection'
    )


if __name__ == '__main__':
    run(sys.argv[1])
