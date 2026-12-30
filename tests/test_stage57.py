"""Real service integration: privacy, persistence, administrator controls and reclamation."""

import pathlib
import sys
import tempfile
import subprocess
from contextlib import closing
from test_runtime import Client
from test_board import Server
from test_members import auth, PASSWORD
from test_mail import send, read as mail_read
from test_ui import Menu


def new_guest_output(port):
    # The initial prompt may precede the queued shutdown notice.
    with closing(Menu(port)) as guest:
        return guest.until() + guest.cmd('PING')


def cmd(c, text):
    c.send((text + '\n').encode())
    return c.line()


def through(c, end):
    out = []
    while True:
        row = c.line()
        out.append(row)
        if row.startswith(end):
            return b'\n'.join(out)


def gather(c, text):
    c.send(b'GATHER\n')
    through(c, b'GATHER END')
    assert b'70 characters' in c.line()
    c.send((text + '\n//\n').encode())
    c.expect(b'GATHER SAVED')


def register_members(binary, board, users):
    server = Server(binary, board, members=users, language='en')
    alice = Client(server.port)
    bob = Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        server.close()


def prepare_file(ctl, vault, work_dir):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    file = work_dir / 'payload'
    file.write_bytes(b'public payload')
    subprocess.run(
        [ctl, 'import', str(vault), str(file), 'public.bin', 'desc'],
        check=True,
        capture_output=True,
    )


def check_member_and_guest_limits(bob, visitor):
    for text in [
        'CONNECTIONS',
        'ANNOUNCE forbidden',
        'DISCONNECT 1 CONFIRM',
        'SHUTDOWN 1 forbidden',
        'SHUTDOWN CANCEL',
    ]:
        assert cmd(bob, text) == b'ERR admin required', text
    assert cmd(visitor, 'GATHER') == b'ERR login required'


def check_profile_search(alice, bob):
    for key in ['LOCATION', 'OCCUPATION', 'INTERESTS', 'WEBSITE', 'CONTACT']:
        assert cmd(bob, key + ' profile-' + key) == b'PROFILE SAVED'
    bob.send(b'PROFILE bob\n')
    profile = through(bob, b'END PROFILE')
    assert b'LOCATION profile-LOCATION' in profile and b'CONTACT profile-CONTACT' in profile
    alice.send(b'PROFILES profile-INTERESTS\n')
    assert b'bob' in through(alice, b'END NEXT')


def check_gather_retention(alice, bob):
    gather(bob, 'old-one')
    gather(bob, 'keep-two')
    gather(alice, '新' * 70)
    alice.send(b'GATHER\n')
    out = through(alice, b'GATHER END')
    assert b'old-one' not in out and out.index(b'keep-two') < out.index(
        ('新' * 70).encode()
    )
    alice.line()
    alice.send(('新' * 71 + '\n').encode())
    assert b'70 characters' in alice.line()
    assert cmd(alice, '/CANCEL') == b'CANCELLED'


def check_private_guest_mail(visitor, alice, bob):
    visitor.send(b'SYSOPMAIL visitor\n')
    assert b'Compose mail' in visitor.line()
    visitor.send(b'private guest body\n.\n')
    visitor.expect(b'SYSOP MAIL SENT')
    assert b'30 seconds' in cmd(visitor, 'SYSOPMAIL too-fast')
    assert b'FROM guest' in mail_read(alice, 1) and b'private guest body' in mail_read(alice, 1)
    assert mail_read(bob, 1) == b'MAIL ERROR unavailable'
    assert cmd(visitor, 'MAIL READ 1') == b'ERR login required'


def check_dated_mail(bob, alice):
    send(bob, 'alice', 'dated', 'inbox data')
    alice.send(b'MAIL NEWS 1970-01-01\n')
    out = through(alice, b'MAIL END')
    assert b'visitor' in out and b'dated' in out
    alice.send(b'MAIL NEWS 9999-12-31\n')
    assert b'MAIL ROW' not in through(alice, b'MAIL END')
    assert cmd(alice, 'MAIL NEWS 2025-02-29') == b'ERR command'


def delete_disposable_mail(server, alice, bob):
    # Guest deletion uses the recipient as compaction actor (guest has no account).
    other_guest = Client(server.port)
    try:
        other_guest.send(b'SYSOPMAIL disposable\n')
        other_guest.line()
        other_guest.send(b'delete-private-guest\n.\n')
        other_guest.expect(b'SYSOP MAIL SENT')
    finally:
        other_guest.close()
    assert cmd(alice, 'MAIL DELETE 3').startswith(b'MAIL DELETE CONFIRM')
    assert cmd(alice, 'Y') == b'MAIL DELETED 3'
    cmd(alice, 'MAIL EXIT')
    cmd(bob, 'MAIL EXIT')


def confirm_file_deletion(alice):
    answer = cmd(alice, 'FILEDELETE 1 CONFIRM')
    assert answer == b'FILE DELETED 1', answer


def check_file_deletion(bob, alice, vault):
    assert cmd(bob, 'FILEDELETE 1 CONFIRM') == b'ERR vault denied'
    assert cmd(alice, 'FILEDELETE 1') == b'ERR vault syntax'
    confirm_file_deletion(alice)
    assert not (vault / '00000001.bin').exists()
    confirm_file_deletion(alice)
    assert cmd(alice, 'FILERESTORE 1 CONFIRM') == b'ERR no file'
    assert cmd(alice, 'FILE 1') == b'ERR no file'


def check_connections_and_disconnect(alice, visitor):
    alice.send(b'CONNECTIONS\n')
    out = through(alice, b'END CONNECTIONS')
    guest = int(visitor.greeting.split()[1])
    assert f'CONNECTION {guest} guest'.encode() in out
    rows = [line.split() for line in out.splitlines() if line.startswith(b'CONNECTION ')]
    assert len(rows) == 3 and {row[2] for row in rows} == {b'alice', b'bob', b'guest'}, out
    for row in rows:
        assert len(row) == 13 and row[3] == b'BBS' and row[4] == b'RAW', row
        assert row[5].startswith(b'127.0.0.1:') and all(
            field.isdigit() for field in row[6:]
        ), row
        assert int(row[7]) <= int(row[6]) and int(row[11]) > 0 and int(row[12]) > 0, row
    assert cmd(alice, f'DISCONNECT {guest} CONFIRM') == f'DISCONNECTED {guest}'.encode()
    assert not visitor.sock.recv(1)


def compact_guest_mail(work_dir, users):
    # Reload all added journals and compact guest mail without changing IDs/privacy.
    target = work_dir / 'mail.compact'
    subprocess.run(
        [sys.executable, 'scripts/notes_compact.py', 'mail', str(users) + '.mail', str(target)],
        check=True,
        capture_output=True,
    )
    target.replace(str(users) + '.mail')


def check_reloaded_records(alice, bob):
    auth(alice, 'alice')
    auth(bob, 'bob')
    alice.send(b'GATHER READ\n')
    out = through(alice, b'GATHER END')
    assert b'keep-two' in out and b'old-one' not in out
    assert b'private guest body' in mail_read(alice, 1)
    assert mail_read(alice, 3) == b'MAIL ERROR unavailable'
    cmd(alice, 'MAIL EXIT')
    bob.send(b'PROFILE bob\n')
    assert b'profile-WEBSITE' in through(bob, b'END PROFILE')


def publish_chat_message(alice):
    alice.send(b'CHAT\n')
    through(alice, b'CHAT JOIN')
    alice.send(b'persist-public\n')
    through(alice, b'CHAT SAY')
    alice.send(b'//\n')
    alice.expect(b'CHAT CLOSED')


def check_chat_restart_and_shutdown(binary, board, users, admins, opts):
    server = Server(binary, board, members=users, admins=admins, language='en', options=opts)
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        alice.send(b'CHAT\n')
        out = through(alice, b'CHAT JOIN')
        assert b'persist-public' in out
        alice.send(b'//\n')
        alice.expect(b'CHAT CLOSED')
        assert cmd(alice, 'SHUTDOWN 1 integration-stop') == b'SHUTDOWN SCHEDULED 1'
        server.proc.wait(timeout=8)
        assert server.proc.returncode == 0
    finally:
        alice.close()
        server.close()


def check_menu_notifications(binary, board, users, admins):
    # Real menu notification preserves the draft and never crosses into password input.
    server = Server(binary, board, members=users, admins=admins, language='en', menu=True)
    alice = Menu(server.port)
    bob = Menu(server.port)
    try:
        alice.until()
        bob.until()
        alice.cmd('LOGIN alice', '> ')
        alice.cmd(PASSWORD)
        bob.cmd('LOGIN bob', '> ')
        bob.cmd(PASSWORD)
        alice.cmd('PAGER OFF')
        bob.cmd('PAGER OFF')
        assert 'ANNOUNCE' not in bob.cmd('MENU')
        assert 'ANNOUNCE' in alice.cmd('MENU')
        alice.cmd('ANNOUNCE hello-everyone')
        out = bob.cmd('PING')
        assert 'hello-everyone' in out
        alice.cmd('SHUTDOWN 60 maintenance')
        assert '60 seconds' in bob.cmd('PING')
        assert 'maintenance' in new_guest_output(server.port)
        alice.cmd('SHUTDOWN CANCEL')
        assert 'cancelled' in bob.cmd('PING')
        assert 'maintenance' not in new_guest_output(server.port)
    finally:
        alice.close()
        bob.close()
        server.close()


def start_vault_server(binary, board, users, admins, vault, opts):
    return Server(
        binary, board, members=users, admins=admins, vault=vault, language='en', options=opts
    )


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='stage57-') as directory:
        work_dir = pathlib.Path(directory)
        board = work_dir / 'board'
        users = work_dir / 'users'
        admins = work_dir / 'admins'
        vault = work_dir / 'vault'
        register_members(binary, board, users)
        admins.write_text('1\n')
        prepare_file(ctl, vault, work_dir)
        opts = ['--gather-count', '2']
        server = start_vault_server(binary, board, users, admins, vault, opts)
        alice, bob, visitor = Client(server.port), Client(server.port), Client(server.port)
        try:
            auth(alice, 'alice')
            auth(bob, 'bob')
            check_member_and_guest_limits(bob, visitor)
            check_profile_search(alice, bob)
            check_gather_retention(alice, bob)
            check_private_guest_mail(visitor, alice, bob)
            check_dated_mail(bob, alice)
            delete_disposable_mail(server, alice, bob)
            check_file_deletion(bob, alice, vault)
            check_connections_and_disconnect(alice, visitor)
            assert cmd(alice, 'SHUTDOWN 30 test-stop') == b'SHUTDOWN SCHEDULED 30'
            assert cmd(alice, 'SHUTDOWN CANCEL') == b'SHUTDOWN CANCELLED'
        finally:
            alice.close()
            bob.close()
            visitor.close()
            server.close()
        compact_guest_mail(work_dir, users)
        server = start_vault_server(binary, board, users, admins, vault, opts)
        alice = Client(server.port)
        bob = Client(server.port)
        try:
            check_reloaded_records(alice, bob)
            publish_chat_message(alice)
        finally:
            alice.close()
            bob.close()
            server.close()
        check_chat_restart_and_shutdown(binary, board, users, admins, opts)
        check_menu_notifications(binary, board, users, admins)
    print(
        'PASS: Gather limits/retention; profiles/search; private guest mail+compaction; date search; physical delete/retry/restart; admin ACL, broadcast, disconnect, scheduled stop; persistent public chat'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
