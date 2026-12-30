"""Retention preserves totals, whole connections, Gather state, backups and locks."""

import importlib.util
import pathlib
import tempfile
import time
import sys
import subprocess
import hashlib
from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows, counts

BASE = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('retention', BASE / 'scripts/log-retain.py')
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


def record(kind, actor, target, text, stamp):
    return dict(kind=kind, actor=actor, target=target, text=text, time=stamp)


def data(magic, records):
    for i, r in enumerate(records, 1):
        r['seq'] = i
    return m.encode(magic, records)


def refuses(fn):
    try:
        fn()
    except (ValueError, OSError):
        return
    raise AssertionError('expected refusal')


def register_members(binary, board, members, admins):
    server = Server(binary, board, members=members)
    client = Client(server.port)
    auth(client, 'admin', True)
    client.close()
    client = Client(server.port)
    auth(client, 'bob', True)
    client.close()
    server.close()
    admins.write_text('1\n')


def seed_vault(ctl, vault, root):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    source = root / 'payload'
    source.write_bytes(b'abc')
    subprocess.run(
        [ctl, 'import', str(vault), str(source), 'file', 'description'],
        check=True,
        capture_output=True,
    )


def retain_connections(user, root, old, now):
    original = data(
        b'LNUSER01',
        [
            record('C', 0, 0, 'RAW', old),
            record('L', 2, 1, '', old + 1),
            record('T', 2, 1, '65000', old + 66),
            record('E', 2, 1, '70000', old + 71),
            record('C', 0, 0, 'TELNET', now - 20),
            record('L', 2, 5, '', now - 19),
            record('E', 2, 5, '5000', now - 14),
        ],
    )
    user.write_bytes(original)
    result = m.run(user, root / 'retained-user', 30, now=now)
    assert result['output_records'] == 4
    assert (
        user.read_bytes() == original
        and (root / 'retained-user/archive.dat').read_bytes() == original
    )
    retained = (root / 'retained-user/retained.dat').read_bytes()
    magic, entries = m.read_rows(retained)
    assert entries[0]['kind'] == 'S' and entries[0]['text'].startswith('1 70000 ')
    assert entries[-1]['target'] == 2
    m.run(root / 'retained-user/retained.dat', root / 'second', 30, now=now)
    assert (root / 'second/retained.dat').read_bytes() == retained
    return retained


def check_unclosed_session(old, now):
    # A session crossing the cutoff is retained whole; an unclosed session too.
    unclosed = data(
        b'LNUSER01',
        [
            record('C', 0, 0, 'RAW', old),
            record('L', 2, 1, '', old + 1),
            record('T', 2, 1, '65000', old + 66),
        ],
    )
    magic, entries = m.read_rows(unclosed)
    assert len(m.retain(magic, entries, now - 30 * 86400, 16)) == 3


def check_shared_connection(old, now):
    # Clean login/logout within one connection, then another user logs in.
    multi = data(
        b'LNUSER01',
        [
            record('C', 0, 0, 'RAW', old),
            record('L', 2, 1, '', old + 1),
            record('O', 2, 1, '7000', old + 8),
            record('L', 1, 1, '', old + 9),
            record('E', 1, 1, '9000', old + 18),
        ],
    )
    magic, entries = m.read_rows(multi)
    summaries = m.retain(magic, entries, now - 30 * 86400, 16)
    assert {r['actor']: r['text'].split()[:2] for r in summaries} == {
        1: ['1', '9000'],
        2: ['1', '7000'],
    }


def retain_downloads(downloads, root, old, now):
    download_rows = [
        record('D', 0, 1, f'legacy-member:2 {i:032x} 3', old + i) for i in range(1, 13)
    ]
    downloads.write_bytes(data(b'LNDOWN01', download_rows))
    m.run(downloads, root / 'retained-download', 30, now=now)
    retained_downloads = (root / 'retained-download/retained.dat').read_bytes()
    assert len(retained_downloads) == 4104
    return retained_downloads


def check_preserved_totals(admin):
    assert counts(admin) == 12
    assert b'LOGINS 2 SECONDS 75' in rows(admin, 'USERSTATS 2', b'END USERSTATS')[0]
    assert b' S ' not in b'\n'.join(rows(admin, 'USERLOG ALL'))
    assert b'DOWNLOADROW' not in b'\n'.join(rows(admin, 'FILEHISTORY'))
    assert (
        cmd(admin, 'FILEDONE ' + ('1'.zfill(32)) + ' ' + hashlib.sha256(b'abc').hexdigest())
        == b'ERR download ticket'
    )
    assert counts(admin) == 12


def check_locked_logs(user, downloads, root):
    # The running runtime owns the same exclusive log locks.
    refuses(lambda: m.run(user, root / 'locked', 30))
    assert not (root / 'locked').exists()
    refuses(lambda: m.run(downloads, root / 'locked-down', 30))
    assert not (root / 'locked-down').exists()


def install_overlapping_sessions(user, root, old, now):
    # An old unclosed session must not overwrite a newer summarized last login.
    overlapping = data(
        b'LNUSER01',
        [
            record('C', 0, 0, 'RAW', old - 1000),
            record('L', 2, 1, '', old - 999),
            record('C', 0, 0, 'RAW', old),
            record('L', 2, 3, '', old + 1),
            record('E', 2, 3, '5000', old + 6),
        ],
    )
    user.write_bytes(overlapping)
    m.run(user, root / 'overlapping', 30, now=now)
    user.write_bytes((root / 'overlapping/retained.dat').read_bytes())


def retain_chat(root, old, now):
    chat = root / 'chat'
    chat.write_bytes(
        data(
            b'LNCHAT01',
            [
                record('S', 2, 0, 'bob\tBob\told text', old),
                record('S', 2, 0, 'bob\tBob\trecent text', now),
            ],
        )
    )
    m.run(chat, root / 'retained-chat', 30, now=now)
    assert len((root / 'retained-chat/retained.dat').read_bytes()) == 4104
    return chat


def check_gather_window(root, old, now):
    activity = root / 'activity'
    activity.write_bytes(
        data(
            b'LNACTV01',
            [record('G', 2, 0, f'message {i}\r\n', old + i) for i in range(20)]
            + [record('A', 1, 0, 'old notice', old)],
        )
    )
    m.run(activity, root / 'retained-activity', 30, gather_count=16, now=now)
    _, r = m.read_rows((root / 'retained-activity/retained.dat').read_bytes())
    assert len(r) == 16 and r[0]['text'] == 'message 4\r\n'


def check_rejected_inputs(chat, root, old):
    unchanged = chat.read_bytes()
    m.run(chat, None, 0, check=True)
    assert chat.read_bytes() == unchanged
    refuses(lambda: m.run(chat, root / 'retained-chat', 30))
    broken = root / 'broken'
    broken.write_bytes(unchanged[:-1])
    refuses(lambda: m.run(broken, root / 'bad-output', 30))
    assert not (root / 'bad-output').exists()
    state = root / 'state'
    state.write_bytes(b'LNCAT001')
    refuses(lambda: m.run(state, root / 'bad-state', 30))
    invalid = root / 'invalid'
    invalid.write_bytes(
        data(b'LNCHAT01', [record('E', 2, 12, '0', old)]).replace(b'LNCHAT01', b'LNUSER01', 1)
    )
    refuses(lambda: m.run(invalid, root / 'bad-user', 30))


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    now = int(time.time())
    old = now - 100 * 86400
    with tempfile.TemporaryDirectory(prefix='retain59-') as directory:
        root = pathlib.Path(directory)
        board = root / 'notes'
        members = root / 'members'
        admins = root / 'admins'
        vault = root / 'vault'
        register_members(binary, board, members, admins)
        seed_vault(ctl, vault, root)
        user = pathlib.Path(str(members) + '.userlog')
        retained = retain_connections(user, root, old, now)
        check_unclosed_session(old, now)
        check_shared_connection(old, now)
        downloads = vault / 'downloads.dat'
        retained_downloads = retain_downloads(downloads, root, old, now)
        # Safe explicit test-copy installation; real source remains in its archive.
        user.write_bytes(retained)
        downloads.write_bytes(retained_downloads)
        server = Server(binary, board, members=members, admins=admins, vault=vault)
        admin = Client(server.port)
        try:
            auth(admin, 'admin')
            check_preserved_totals(admin)
            check_locked_logs(user, downloads, root)
        finally:
            admin.close()
            server.close()
        install_overlapping_sessions(user, root, old, now)
        server = Server(binary, board, members=members, admins=admins, vault=vault)
        admin = Client(server.port)
        try:
            auth(admin, 'admin')
            assert (
                f'LOGINS 2 SECONDS 5 LAST {old + 1}'.encode()
                in rows(admin, 'USERSTATS 2', b'END USERSTATS')[0]
            )
        finally:
            admin.close()
            server.close()
        chat = retain_chat(root, old, now)
        check_gather_window(root, old, now)
        check_rejected_inputs(chat, root, old)
    print(
        'PASS retention: stable totals/replay, whole sessions, receipt rejection, backup integrity, Gather, lock/corruption/state refusal'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
