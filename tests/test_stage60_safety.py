"""Inherited passwords/ACLs, SIGOP scope, exact INFO limits, and write failures."""

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import importlib.util
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows
from test_stage60 import password


def invalid_text_edits(profile):
    """Well-framed rows that violate the profile or guide transaction rules."""

    def event(kind, text='', actor=1, target=2):
        return dict(kind=kind, actor=actor, target=target, time=1, text=text)

    prefix = '1 ' if profile else ''
    start = event('I', prefix + '1')
    part = event('J', 'x')
    end = event('E')
    for size in ('01', '+1', ' 1', '1 '):
        yield 'noncanonical ' + repr(size), [event('I', prefix + size), part, end]
    yield 'changed actor', [start, event('J', 'x', actor=3), end]
    yield 'changed target', [start, part, event('E', target=3)]
    yield 'empty fragment', [start, event('J'), part, end]
    yield 'extra fragment', [start, part, part, end]
    yield 'incomplete', [start, end]
    yield 'commit payload', [start, part, event('E', 'x')]
    yield 'missing commit', [start, part]
    yield 'nested start', [start, start, part, end]
    if profile:
        yield 'noncanonical field', [event('I', '01 1'), part, end]
        yield 'interleaved visibility', [start, event('V', '1 0'), part, end]
        yield 'noncanonical mode', [event('V', '1 01')]


def invalid_board_ids(moves):
    """Valid row framing, invalid positive IDs or move boundaries."""
    if moves:
        cases = (
            ('M', '03 4 1'),
            ('M', '3 +4 1'),
            ('S', '3 4 01'),
            ('M', '3  4 1'),
            ('S', '3 4 1 '),
            ('M', '3 4 0'),
            ('S', '3 4 2147483647'),
            ('M', '3 4 4294967297'),
        )
    else:
        cases = (('R', '0'), ('P', '03'), ('R', '+3'), ('P', '3 '), ('R', '4294967299'))
    for kind, text in cases:
        yield repr(text), [dict(kind=kind, actor=1, target=1, time=1, text=text)]


def reject_invalid_edits(binary, board, users, retention):
    """Exercise the real loaders with checksums and consecutive sequence IDs."""
    for path, magic, diagnostic, cases in (
        (
            board.with_suffix('.boardpolicy'),
            b'LNBDP001',
            b'board policy:',
            invalid_text_edits(False),
        ),
        (users.with_suffix('.profile'), b'LNPROF01', b'profile:', invalid_text_edits(True)),
        (board.with_suffix('.boardmoves'), b'LNBMOV01', b'board policy:', invalid_board_ids(True)),
        (
            board.with_suffix('.boardaccess'),
            b'LNBACC01',
            b'board access: cannot open',
            invalid_board_ids(False),
        ),
    ):
        original = path.read_bytes()
        assert original.startswith(magic)
        try:
            for reason, events in cases:
                damaged = retention.encode(magic, events)
                path.write_bytes(damaged)
                result = subprocess.run(
                    [binary, '0', str(board), str(users)], capture_output=True, timeout=10
                )
                assert result.returncode and diagnostic in result.stderr, (magic, reason)
                assert path.read_bytes() == damaged, (magic, reason)
        finally:
            path.write_bytes(original)


def register_test_members(binary, board, users):
    server = Server(binary, board, members=users)
    try:
        for name in ('admin', 'sigop', 'alice'):
            alice = Client(server.port)
            try:
                auth(alice, name, True)
            finally:
                alice.close()
    finally:
        server.close()


def set_board_permissions(admin):
    for board_id, parent, acl in ((2, 1, 'all'), (3, 2, 'all'), (4, 1, 'all'), (5, 1, 'u3')):
        assert (
            cmd(admin, f'BOARDSET {board_id}|{parent}|{acl}|member|Board{board_id}|guide')
            == f'BOARD UPDATED {board_id}'.encode()
        )
    assert cmd(admin, 'SIGOP 2 2') == b'SIGOP SET 2 2'
    password(admin, 2, 'Parent-Secret')
    password(admin, 3, 'Child-Secret')
    password(admin, 5, 'Acl-Secret')


def post_in_protected_board(alice, sigop):
    auth(alice, 'alice')
    auth(sigop, 'sigop')
    time.sleep(1.05)
    assert cmd(alice, 'board 3') == b'BOARD PASSWORD'
    assert (
        cmd(alice, 'Child-Secret') == b'BOARD PASSWORD'
    )  # nearest protected ancestor first
    assert cmd(alice, 'Parent-Secret').startswith(b'BOARD 3')
    article_id = post(alice, 'Child post', 'Scoped Body')
    assert b'alice' in b'\n'.join(rows(alice, 'profile alice', b'END PROFILE'))
    return article_id


def check_sigop_scope(guest, sigop):
    assert cmd(guest, 'BOARD 5') == b'ERR board unavailable'
    assert cmd(sigop, 'BOARDPASS 4') == b'ERR admin required'
    assert cmd(sigop, 'INFOEDIT 4') == b'ERR admin required'
    assert cmd(sigop, 'BOARDACCESS 4') == b'ERR admin required'
    assert cmd(sigop, 'BOARDOPTIONS 2 BOARD 90 0 0 3') == b'BOARD OPTIONS SAVED'
    assert cmd(sigop, 'BOARDDELETE 2 CONFIRM') == b'ERR admin required'
    assert cmd(sigop, 'BOARD 2').startswith(b'BOARD 2')  # inherited SIGOP bypass
    assert cmd(sigop, 'BOARD 3').startswith(b'BOARD 3')
    assert read(sigop, 1)[2] == 'Scoped Body\r\n'  # inherited child management


def check_child_password_change(admin, alice, article_id):
    # Parent unlock doesn't imply child unlock after the child's password changes.
    password(admin, 3, 'Changed-Child')
    assert cmd(alice, f'READ {article_id}') == b'ERR board unavailable'
    assert cmd(alice, 'BOARD 3') == b'BOARD PASSWORD'
    assert cmd(alice, 'Changed-Child').startswith(b'BOARD 3')
    assert read(alice, article_id)[2] == 'Scoped Body\r\n'


def check_board_order(admin):
    # Sibling order changes traversal, but root remains first.
    listing = rows(admin, 'BOARDS')
    sequence = [
        int(x.strip().split()[0][1:]) for x in listing if x.strip().startswith(b'#')
    ]
    assert sequence.index(4) < sequence.index(2), listing


def check_guide_limits(admin, sigop):
    # INFO accepts exactly 8192 bytes including CRLF, then rejects overflow without replacing it.
    assert cmd(sigop, 'INFOEDIT 2') == b'BOARD INFO EDIT'
    for _ in range(4):
        sigop.send(b'x' * 2046 + b'\r\n')
    assert cmd(sigop, '/save') == b'BOARD INFO SAVED'
    assert cmd(sigop, 'INFOEDIT 2') == b'BOARD INFO EDIT'
    sigop.send(b'overflow\r\n')
    assert cmd(sigop, '/save') == b'ERR board info limit'
    assert cmd(sigop, '/cancel') == b'CANCELLED'
    assert b'overflow' not in b'\n'.join(rows(sigop, 'INFO 2', b'END INFO'))
    assert cmd(admin, 'INFOEDIT 4') == b'BOARD INFO EDIT'
    admin.send(b'x' * 2000 + b'\r\n')
    admin.send(('y' * 996 + 'あいう\r\n').encode())
    assert cmd(admin, '/save') == b'BOARD INFO SAVED'


def check_access_logging(admin, alice, board, article_id):
    # Disabled log capture also releases old stored access rows for that board.
    assert cmd(admin, 'BOARDOPTIONS 3 BOARD 3 0 0 0') == b'BOARD OPTIONS SAVED'
    before = pathlib.Path(str(board) + '.boardaccess').stat().st_size
    read(alice, article_id)
    assert pathlib.Path(str(board) + '.boardaccess').stat().st_size == before
    assert cmd(admin, 'BOARDOPTIONS 3 BOARD 3 0 0 1') == b'BOARD OPTIONS SAVED'
    read(alice, article_id)


def reject_incomplete_guide(binary, board, users):
    # A missing INFO commit must never expose a partially saved guide.
    policy = pathlib.Path(str(board) + '.boardpolicy')
    original = policy.read_bytes()
    chunks = [original[i : i + 4096] for i in range(8, len(original), 4096)]
    end = max(i for i, row in enumerate(chunks) if row[:1] == b'E')
    policy.write_bytes(original[:8] + b''.join(chunks[:end]))
    failed = subprocess.run(
        [binary, '0', str(board), str(users)], capture_output=True, timeout=10
    )
    assert failed.returncode and policy.read_bytes() == original[:8] + b''.join(chunks[:end])
    policy.write_bytes(original)
    return original


def load_retention_module():
    spec = importlib.util.spec_from_file_location(
        'retention', pathlib.Path(__file__).resolve().parents[1] / 'scripts/log-retain.py'
    )
    retention = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(retention)
    return retention


def check_guide_fragments(retention, original):
    # read_rows decodes each fragment independently, including the boundary
    # just before the first multibyte character in board 4's guide.
    _, records = retention.read_rows(original, {b'LNBDP001'})
    guide = [row for row in records if row['target'] == 4 and row['kind'] in 'IJE']
    assert [row['kind'] for row in guide] == ['I', 'J', 'J', 'E']
    assert all(row['actor'] == 1 for row in guide)
    body = guide[1]['text'] + guide[2]['text']
    assert 'あいう' in body and guide[0]['text'] == str(len(body.encode('utf-8')))
    assert guide[-1]['text'] == ''


def reject_missing_sidecars(binary, board, users):
    for suffix in ('.boardpolicy', '.boardmoves', '.boardaccess'):
        file = pathlib.Path(str(board) + suffix)
        saved = file.read_bytes()
        file.unlink()
        failed = subprocess.run(
            [binary, '0', str(board), str(users)], capture_output=True, timeout=10
        )
        assert failed.returncode and not file.exists(), suffix
        file.write_bytes(saved)


def copy_fault_inputs(data_dir, fault_dir):
    fault_dir.mkdir()
    for f in data_dir.iterdir():
        if f.is_file():
            shutil.copy2(f, fault_dir / f.name)


def check_failed_move(binary, data_dir, resource, signal):
    # Fail the first move journal append: no success receipt, no article relocation.
    fault_dir = data_dir / 'fault'
    copy_fault_inputs(data_dir, fault_dir)

    def constrain():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024))

    server = Server(
        binary,
        fault_dir / 'notes',
        members=fault_dir / 'users',
        admins=fault_dir / 'admins',
        options=['--user-log', '-'],
        preexec_fn=constrain,
    )
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        cmd(admin, 'BOARD 3')
        assert cmd(admin, 'MOVE 1 4 CONFIRM') == b'ERR board policy storage'
    finally:
        admin.close()
        server.close()
    damaged = (fault_dir / 'notes.boardmoves').read_bytes()
    assert len(damaged) == 1024
    result = subprocess.run(
        [binary, '0', str(fault_dir / 'notes'), str(fault_dir / 'users')], capture_output=True, timeout=10
    )
    assert result.returncode and (fault_dir / 'notes.boardmoves').read_bytes() == damaged


def check_failed_access_log(binary, data_dir, resource, signal, action):
    fault_dir = data_dir / ('fault-log-' + action)
    copy_fault_inputs(data_dir, fault_dir)
    log = fault_dir / 'notes.boardaccess'
    limit = log.stat().st_size + 100

    def loglimit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary,
        fault_dir / 'notes',
        members=fault_dir / 'users',
        admins=fault_dir / 'admins',
        options=['--user-log', '-'],
        preexec_fn=loglimit,
    )
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        cmd(admin, 'BOARD 3')
        if action == 'READ':
            assert cmd(admin, 'READ 1') == b'ERR board access storage'
        else:
            assert cmd(admin, 'POST committed').startswith(b'EDIT')
            admin.send(b'saved body\r\n')
            assert cmd(admin, '.') == b'POST SAVED LOG FAILED 2'
    finally:
        admin.close()
        server.close()
    assert log.stat().st_size == limit
    damaged = log.read_bytes()
    result = subprocess.run(
        [binary, '0', str(fault_dir / 'notes'), str(fault_dir / 'users')],
        capture_output=True,
        timeout=10,
    )
    assert result.returncode and log.read_bytes() == damaged
    if action == 'POST':
        assert b'saved body' in (fault_dir / 'notes').read_bytes()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='stage60-safety-') as directory:
        data_dir = pathlib.Path(directory)
        board = data_dir / 'notes'
        users = data_dir / 'users'
        admins = data_dir / 'admins'
        register_test_members(binary, board, users)
        admins.write_text('1\n')
        server_options = dict(members=users, admins=admins)
        server = Server(binary, board, **server_options)
        admin = Client(server.port)
        auth(admin, 'admin')
        try:
            set_board_permissions(admin)
            alice, sigop, guest = Client(server.port), Client(server.port), Client(server.port)
            try:
                article_id = post_in_protected_board(alice, sigop)
                check_sigop_scope(guest, sigop)
                check_child_password_change(admin, alice, article_id)
                check_board_order(admin)
                check_guide_limits(admin, sigop)
                check_access_logging(admin, alice, board, article_id)
            finally:
                alice.close()
                sigop.close()
                guest.close()
        finally:
            admin.close()
            server.close()
        original = reject_incomplete_guide(binary, board, users)
        retention = load_retention_module()
        check_guide_fragments(retention, original)
        reject_invalid_edits(binary, board, users, retention)
        retention.run(pathlib.Path(str(board) + '.boardaccess'), data_dir / 'retained', 0)
        reject_missing_sidecars(binary, board, users)
        if os.name == 'posix':
            import fault_io as resource
            import signal

            check_failed_move(binary, data_dir, resource, signal)
            for action in ('READ', 'POST'):
                check_failed_access_log(binary, data_dir, resource, signal, action)
    print(
        'PASS stage60 safety: inherited passwords, ACL/SIGOP scope, username case, order, INFO boundary/UTF-8/incomplete commit, missing sidecars and disabled retention; '
        + (
            'POSIX move/read/post short-write handling'
            if os.name == 'posix'
            else 'POSIX fault tests not run on Windows'
        )
    )


if __name__ == '__main__':
    run(sys.argv[1])
