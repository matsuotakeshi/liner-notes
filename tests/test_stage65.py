"""Stage65 real-socket permission, author audit, branch and deletion restart tests."""

from pathlib import Path
import sys
import tempfile
import subprocess
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd as rawcmd, rows


def cmd(c, s):
    r = rawcmd(c, s)
    print(s, repr(r), flush=True)
    return r


def register_members(start, admins):
    server = start()
    for name in ('admin', 'sigop', 'alice'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()
    admins.write_text('1\n')


def configure_board_tree(admin):
    for value in (
        '2|1|all|all|Public|public',
        '3|1|member|member|Other|other',
        '4|2|all|all|Child|child',
    ):
        assert cmd(admin, 'BOARDSET ' + value).startswith(b'BOARD UPDATED')
    assert cmd(admin, 'SIGOP 2 2').startswith(b'SIGOP SET')


def check_guest_post(sigop, guest):
    assert cmd(sigop, 'BOARDGUEST 3 ON') == b'ERR admin required'
    assert cmd(sigop, 'boardguest 2 on') == b'BOARD GUEST SAVED'
    assert cmd(guest, 'HANDLE visitor') == b'GUEST HANDLE guest:visitor'
    assert cmd(guest, 'BOARD 2').startswith(b'BOARD 2')
    first = post(guest, 'guest note', 'anonymous body')
    guest.send(f'READ {first}\n'.encode())
    assert b'AUTHOR guest:visitor' in guest.line()
    while guest.line() != b'END':
        pass
    return first


def add_branch(admin, first):
    assert cmd(admin, 'BOARD 2').startswith(b'BOARD 2')
    child = post(admin, 'child', 'reply', first)
    leaf = post(admin, 'leaf', 'leaf', child)
    return child, leaf


def check_author_change(alice, sigop, first):
    assert cmd(alice, f'AUTHOR {first} 3 CONFIRM') == b'ERR admin required'
    assert cmd(sigop, f'author {first} 3 confirm').startswith(b'AUTHOR CHANGED')
    assert cmd(sigop, 'BOARD 2').startswith(b'BOARD 2')
    assert any(b'AUTHOR' in entry for entry in rows(sigop, f'AUDIT ARTICLE {first}'))


def check_branch_move(admin, child, leaf):
    assert cmd(admin, f'MOVEBRANCH {child} 3 CONFIRM').startswith(b'THREAD MOVED')
    assert cmd(admin, 'BOARD 3').startswith(b'BOARD 3')
    assert read(admin, child)[0] == 0
    assert read(admin, leaf)[0] == child


def check_preferences_after_login(admin):
    assert cmd(admin, 'MENUMODE EXPERT') == b'MENU MODE SAVED'
    assert b'ja' in cmd(admin, 'LANG ja')
    assert cmd(admin, 'PAGER ON') == b'PAGER ON'
    assert cmd(admin, 'LOGOUT') == b'LOGGED OUT'
    auth(admin, 'admin')
    assert cmd(admin, 'PREFS') == b'PREFS STORED ja ON'


def check_cascade_after_restart(start, child, leaf):
    server = start()
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        assert cmd(admin, 'BOARD 2').startswith(b'ERR')
        assert cmd(admin, 'BOARD 4').startswith(b'ERR')
        assert cmd(admin, 'BOARD 3').startswith(b'BOARD 3')
        assert read(admin, leaf)[0] == child
    finally:
        admin.close()
        server.close()


def compact_stopped_copy(directory):
    # Compact a stopped copy with the new author and branch events; preserve originals.
    root = Path(__file__).resolve().parents[1]
    snapshot = directory / 'snapshot'
    import shutil

    snapshot.mkdir()
    for source in list(directory.iterdir()):
        if source.is_file():
            shutil.copy2(source, snapshot / source.name)
    archive = directory / 'backup.tar'
    compact = directory / 'compact'
    subprocess.run(
        [
            sys.executable,
            str(root / 'scripts/maintenance.py'),
            'backup',
            '--root',
            str(snapshot),
            '--board',
            'notes',
            '--members',
            'members',
            str(archive),
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    subprocess.run(
        [
            sys.executable,
            str(root / 'scripts/maintenance.py'),
            'compact',
            str(archive),
            str(compact),
            '--all-stores',
            '--reclaim-withdrawn',
            '--tools-dir',
            str(root),
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    return compact


def check_compacted_tree(binary, compact, child, leaf):
    server = Server(
        binary, compact / 'notes', members=compact / 'members', admins=compact / 'admins'
    )
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        assert cmd(admin, 'BOARD 3').startswith(b'BOARD 3')
        assert read(admin, leaf)[0] == child
        assert cmd(admin, 'BOARD 2').startswith(b'ERR')
    finally:
        admin.close()
        server.close()


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='ln65-') as tmp:
        directory = Path(tmp)
        board = directory / 'notes'
        members = directory / 'members'
        admins = directory / 'admins'
        clients = []

        def start():
            return Server(
                binary,
                board,
                members=members,
                admins=admins if admins.exists() else None,
                language='en',
            )

        register_members(start, admins)
        server = start()
        try:
            admin, sigop, alice, guest = [Client(server.port) for _ in range(4)]
            clients = [admin, sigop, alice, guest]
            for client, name in ((admin, 'admin'), (sigop, 'sigop'), (alice, 'alice')):
                auth(client, name)
            configure_board_tree(admin)
            sigop.close()
            sigop = Client(server.port)
            auth(sigop, 'sigop')
            clients[1] = sigop
            first = check_guest_post(sigop, guest)
            child, leaf = add_branch(admin, first)
            check_author_change(alice, sigop, first)
            check_branch_move(admin, child, leaf)
            check_preferences_after_login(admin)
            for client in clients:
                client.close()
            clients = []
            server.close()
            server = start()
            admin = Client(server.port)
            clients = [admin]
            auth(admin, 'admin')
            assert cmd(admin, 'BOARD 3').startswith(b'BOARD 3')
            assert read(admin, child)[0] == 0
            assert cmd(admin, 'BOARDDELETEALL 2 CASCADE CONFIRM') == b'BOARD TREE DELETED'
        finally:
            for client in clients:
                client.close()
            server.close()
        check_cascade_after_restart(start, child, leaf)
        compact = compact_stopped_copy(directory)
        check_compacted_tree(binary, compact, child, leaf)
    print('stage65 core permissions/restart/compaction passed')


if __name__ == '__main__':
    run(sys.argv[1])
