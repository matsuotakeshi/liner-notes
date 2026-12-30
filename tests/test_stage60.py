"""Stage60 board isolation, durable management, limits, import and retention."""

import pathlib
import sys
import tempfile
import time
import subprocess
import importlib.util
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows

ROOT = pathlib.Path(__file__).resolve().parents[1]
SECRET = 'Board-Mixed-Secret-60'


def password(c, board, value):
    time.sleep(1.05)
    assert cmd(c, f'BOARDPASS {board}') == b'NEW PASSWORD'
    assert cmd(c, value) == b'CONFIRM PASSWORD'
    assert cmd(c, value) == b'BOARD PASSWORD SAVED'


def enter(c, board, value=SECRET):
    time.sleep(1.05)
    assert cmd(c, f'BOARD {board}') == b'BOARD PASSWORD'
    assert cmd(c, value).startswith(f'BOARD {board} '.encode())


def register_members(binary, board, members, admins):
    server = Server(binary, board, members=members)
    for name in ('admin', 'alice', 'bob'):
        member = Client(server.port)
        auth(member, name, True)
        member.close()
    server.close()
    admins.write_text('1\n')


def check_menu_lifecycle(admin):
    for board_id in (2, 3, 4, 5):
        assert (
            cmd(admin, f'boardset {board_id}|1|all|member|Board{board_id}|description')
            == f'BOARD UPDATED {board_id}'.encode()
        )
    assert cmd(admin, 'BOARDOPTIONS 5 menu 1 0 0 3') == b'BOARD OPTIONS SAVED'
    assert b'MENU ORDER 1' in cmd(admin, 'BOARDOPTIONS 5')
    assert cmd(admin, 'BOARD 5').startswith(b'BOARD 5')
    assert cmd(admin, 'POST forbidden') == b'ERR posting denied'
    assert cmd(admin, 'BOARDSET 6|5|all|member|Child|child') == b'BOARD UPDATED 6'
    for invalid in (
        'BOARDACCESS 5 1 2',
        'BOARDPASS 5 NONE',
        'BOARDDELETE 6 CONFIRM EXTRA',
        'MOVE 1 3',
        'INFOEDIT 5 EXTRA',
    ):
        assert cmd(admin, invalid) == b'ERR command'
    assert cmd(admin, 'BOARDDELETE 5 CONFIRM') == b'ERR board not empty'
    assert cmd(admin, 'BOARDDELETE 6 CONFIRM') == b'BOARD DELETED'
    assert cmd(admin, 'BOARDDELETE 5 CONFIRM') == b'BOARD DELETED'
    assert cmd(admin, 'BOARDSET 5|1|all|member|Reused|no') == b'ERR catalog syntax'


def check_posting_limits(admin, member):
    assert cmd(member, 'BOARD 2').startswith(b'BOARD 2')
    root = post(member, 'Original Mixed', 'Body Mixed Case')
    reply = post(member, 'Reply', 'Reply body', root)
    assert cmd(member, f'SEEN {root}').startswith(b'SEEN')
    assert cmd(member, 'BOARDOPTIONS 2') == b'ERR admin required'
    assert cmd(admin, 'BOARDOPTIONS 2 MENU 1 0 0 1000') == b'ERR board not empty'
    assert cmd(admin, 'BOARDOPTIONS 2 BOARD 1 2 0 1000') == b'BOARD OPTIONS SAVED'
    assert cmd(member, 'POST too many').startswith(b'EDIT')
    member.send(b'body\r\n.\r\n')
    assert member.line() == b'ERR board full'
    assert cmd(admin, 'BOARDOPTIONS 2 BOARD 1 0 1 1000') == b'BOARD OPTIONS SAVED'
    assert cmd(member, 'POST too big').startswith(b'EDIT')
    member.send(b'body\r\n.\r\n')
    assert member.line() == b'ERR board full'
    assert cmd(admin, 'BOARDOPTIONS 2 BOARD 1 0 0 1000') == b'BOARD OPTIONS SAVED'
    return root, reply


def check_password_isolation(server, admin, member, guest, root):
    password(admin, 2, SECRET)
    assert cmd(guest, 'READGLOBAL 1') == b'ERR no article'
    assert cmd(guest, 'INFO 2') == b'ERR board unavailable'
    assert b'Original' not in b'\n'.join(rows(guest, 'FIND ALL * *'))
    assert cmd(member, f'READ {root}') == b'ERR board unavailable'
    assert cmd(member, 'BOARD 2') == b'BOARD PASSWORD'
    assert cmd(member, SECRET.lower()) == b'ERR authentication'
    enter(member, 2)
    assert read(member, root)[2] == 'Body Mixed Case\r\n'
    peer = Client(server.port)
    try:
        auth(peer, 'alice')
        assert cmd(peer, 'READGLOBAL 1') == b'ERR no article'
    finally:
        peer.close()


def check_article_import(member, root):
    assert cmd(member, f'get {root}') == b'ARTICLE IMPORTED TO BUFFER'
    assert cmd(member, 'BUFFER') == b'DOCUMENT EDIT'
    preview = rows(member, '/preview', b'END')
    assert b'Body Mixed Case' in b'\n'.join(preview)
    assert cmd(member, '/cancel') == b'CANCELLED'


def check_password_change_during_edit(admin, member, root):
    assert cmd(admin, 'INFOEDIT 2') == b'BOARD INFO EDIT'
    text = 'Mixed guide ' + ('x' * 120) + ' 日本語'
    for i in range(30):
        admin.send((text + '\r\n').encode())
    assert cmd(admin, '/save') == b'BOARD INFO SAVED'
    info = rows(member, 'info 2', b'END INFO')
    assert sum(text.encode() == item for item in info) == 30
    # A queued editor must not bypass a changed board password at commit.
    assert cmd(member, 'POST denied after reset').startswith(b'EDIT')
    member.send(b'private draft\r\n')
    password(admin, 2, SECRET + 'changed')
    assert cmd(member, '.') == b'ERR board unavailable'
    assert cmd(member, f'READ {root}') == b'ERR board unavailable'
    assert cmd(member, 'INFO 2') == b'ERR board unavailable'
    enter(member, 2, SECRET + 'changed')
    assert sum(text.encode() == item for item in rows(member, 'INFO 2', b'END INFO')) == 30


def check_thread_moves(admin, member, root, reply):
    # Administrative reset bypasses only board passwords, not guest ACLs.
    assert cmd(admin, 'BOARD 2').startswith(b'BOARD 2')
    assert cmd(admin, f'HIDE {root}').startswith(b'HIDDEN SAVED')
    assert cmd(admin, f'RESTORE {root}').startswith(b'RESTORED')
    assert cmd(member, 'MOVE 1 3 CONFIRM') == b'ERR admin required'
    assert cmd(admin, f'MOVE {reply} 3 CONFIRM') == b'ERR move target'
    assert cmd(admin, f'MOVE {root} 3 CONFIRM') == f'THREAD MOVED {root} 3'.encode()
    assert cmd(member, f'READ {root}') == b'ERR no article'
    assert cmd(member, 'BOARD 3').startswith(b'BOARD 3')
    assert read(member, root)[2] == 'Body Mixed Case\r\n'
    assert not any(item.startswith(f'#{root} '.encode()) for item in rows(member, 'UNREAD'))
    nested_reply = post(member, 'New reply', 'After move', reply)
    assert cmd(admin, 'BOARD 3').startswith(b'BOARD 3')
    assert cmd(admin, f'MOVE {root} 4 CONFIRM') == f'THREAD MOVED {root} 4'.encode()
    assert cmd(admin, 'BOARDDELETE 2 CONFIRM') == b'BOARD DELETED'
    assert cmd(admin, 'BOARDDELETE 3 CONFIRM') == b'BOARD DELETED'
    assert cmd(admin, 'BOARDDELETE 1 CONFIRM') == b'ERR board not empty'
    return nested_reply


def check_access_log_retention(admin, member, board, root):
    assert cmd(admin, 'BOARDOPTIONS 4 BOARD 4 0 0 2') == b'BOARD OPTIONS SAVED'
    assert cmd(admin, 'BOARD 4').startswith(b'BOARD 4')
    for _ in range(70):
        assert read(admin, root)[2] == 'Body Mixed Case\r\n'
    log = rows(admin, 'BOARDACCESS 4')
    assert sum(item.startswith(b'ACCESSROW ') for item in log) == 2
    assert b' R ' in b'\n'.join(log)
    # Automatic physical retention must also remove old records, not just hide them.
    log_path = pathlib.Path(str(board) + '.boardaccess')
    assert log_path.stat().st_size <= 8 + (2 + 63) * 4096
    assert cmd(admin, 'BOARDOPTIONS 4 BOARD 4 0 0 2') == b'BOARD OPTIONS SAVED'
    assert log_path.stat().st_size == 8 + 2 * 4096
    assert cmd(member, 'BOARDACCESS 4') == b'ERR admin required'
    assert cmd(admin, 'BOARDSET 2|1|all|member|Reuse|no') == b'ERR catalog syntax'


def exercise_board_policies(binary, board, server_options):
    server = Server(binary, board, **server_options)
    admin, member, guest = [Client(server.port) for _ in range(3)]
    try:
        auth(admin, 'admin')
        auth(member, 'alice')
        check_menu_lifecycle(admin)
        root, reply = check_posting_limits(admin, member)
        check_password_isolation(server, admin, member, guest, root)
        check_article_import(member, root)
        check_password_change_during_edit(admin, member, root)
        nested_reply = check_thread_moves(admin, member, root, reply)
        check_access_log_retention(admin, member, board, root)
    finally:
        for item in (admin, member, guest):
            item.close()
        server.close()
    return root, reply, nested_reply


def compact_board_and_logs(directory, board):
    assert SECRET.encode() not in pathlib.Path(str(board) + '.boardpolicy').read_bytes()
    assert board.read_bytes()[:8] == b'RTBOARD5'
    # Compaction preserves physical creation locations; move sidecar replays them.
    compacted = directory / 'compacted'
    result = subprocess.run(
        [
            sys.executable,
            str(ROOT / 'scripts/notes_compact.py'),
            'board',
            str(board),
            str(compacted),
        ],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stderr
    board.write_bytes(compacted.read_bytes())
    spec = importlib.util.spec_from_file_location('retention', ROOT / 'scripts/log-retain.py')
    retention = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(retention)
    log = pathlib.Path(str(board) + '.boardaccess')
    retention.run(log, directory / 'retained', 0)
    log.write_bytes((directory / 'retained/retained.dat').read_bytes())


def check_replayed_thread(binary, board, server_options, root, reply, nested_reply):
    server = Server(binary, board, **server_options)
    admin, member = Client(server.port), Client(server.port)
    try:
        auth(admin, 'admin')
        auth(member, 'alice')
        assert cmd(admin, 'BOARD 2') == b'ERR board unavailable'
        assert cmd(member, 'BOARD 4').startswith(b'BOARD 4')
        assert read(member, nested_reply)[0] == reply
        assert read(member, root)[1] == 'Original Mixed'
        assert cmd(admin, 'BOARD 4').startswith(b'BOARD 4')
        assert b'RESTORE' in b'\n'.join(rows(admin, 'AUDIT'))
        assert (
            len([item for item in rows(admin, 'BOARDACCESS 4') if item.startswith(b'ACCESSROW ')])
            == 2
        )
    finally:
        admin.close()
        member.close()
        server.close()


def check_truncated_sidecars(binary, board, members):
    for suffix in ('.boardpolicy', '.boardmoves', '.boardaccess'):
        sidecar = pathlib.Path(str(board) + suffix)
        data = sidecar.read_bytes()
        sidecar.write_bytes(data[:-1])
        result = subprocess.run(
            [binary, '0', str(board), str(members)], capture_output=True, timeout=15
        )
        assert result.returncode and sidecar.read_bytes() == data[:-1]
        sidecar.write_bytes(data)


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='stage60-') as d:
        directory = pathlib.Path(d)
        board = directory / 'notes'
        members = directory / 'members'
        admins = directory / 'admins'
        register_members(binary, board, members, admins)
        server_options = dict(members=members, admins=admins)
        root, reply, nested_reply = exercise_board_policies(binary, board, server_options)
        compact_board_and_logs(directory, board)
        check_replayed_thread(binary, board, server_options, root, reply, nested_reply)
        check_truncated_sidecars(binary, board, members)
    print(
        'PASS stage60: locked-board isolation/revision, long info, node policies/quotas, article import, move/reply/read-state/restart/compaction, delete/nonreuse, scoped retained access logs and corrupt-tail refusal'
    )


if __name__ == '__main__':
    run(sys.argv[1])
