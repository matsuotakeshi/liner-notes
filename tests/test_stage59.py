"""Stage59 real authorization boundaries, credential revocation, and idle handling."""

import hashlib
import os
import pathlib
import subprocess
import sys
import tempfile
import time
from runtime_startup_fixture import probe_startup
from test_board import Server, post, read
from test_runtime import Client
from test_members import assert_password_record, auth, PASSWORD
from test_stage58 import cmd, rows, counts, receive
from test_telnet import Client as Telnet

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector

NEW = 'stage59-new-private-password'


def upload(port, name, category=''):
    c = LineConnector('127.0.0.1', port, name, PASSWORD)
    try:
        c.upload_category = category
        data = b'owned data'
        ident = c.begin(len(data), hashlib.sha256(data).hexdigest(), 'owned.bin', 'original')
        c.write(ident, 0, data)
        c.finish(ident)
        return ident
    finally:
        c.close()


def closed(c):
    try:
        while c.sock.recv(8192):
            pass
    except (ConnectionResetError, ConnectionAbortedError):
        pass


def prepare_accounts_and_vault(binary, board, members, admins, ctl, vault):
    server = Server(binary, board, members=members)
    for name in ('admin', 'sigop', 'owner', 'other'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()
    admins.write_text('1\n')
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)


def prepare_delegated_boards(admin, owner):
    assert cmd(admin, 'BOARDSET 2|1|all|member|Second|two') == b'BOARD UPDATED 2'
    assert cmd(admin, 'BOARDSET 3|2|all|member|Child|three') == b'BOARD UPDATED 3'
    assert cmd(owner, 'BOARD 2').startswith(b'BOARD 2')
    article = post(owner, 'owned', 'original body')
    assert cmd(owner, 'BOARD 3').startswith(b'BOARD 3')
    child = post(owner, 'child', 'child body')
    return article, child


def check_sigop_assignment(admin, sigop):
    assert cmd(sigop, 'SIGOP 2 2') == b'ERR catalog syntax'
    assert b'SIGOP 2 2' not in b'\n'.join(rows(admin, 'SIGOPS', b'END SIGOPS'))
    assert cmd(admin, 'SIGOP 2 2') == b'SIGOP SET 2 2'


def check_sigop_scope(sigop, other, article, child):
    assert b'SIGOP 2 2' in rows(sigop, 'SIGOPS', b'END SIGOPS')
    assert cmd(sigop, 'BOARD 2').startswith(b'BOARD 2')
    assert cmd(sigop, f'HIDE {article}').startswith(b'HIDDEN SAVED')
    assert cmd(sigop, f'RESTORE {article}').startswith(b'RESTORED')
    assert cmd(sigop, f'RETITLE {article} changed') == f'RETITLED {article}'.encode()
    assert 'changed' in read(sigop, article)[1]
    assert b'HIDE' in b'\n'.join(rows(sigop, 'AUDIT'))
    assert b'Child' in cmd(sigop, 'BOARDINFO 3')
    assert cmd(sigop, 'BOARDINFO 1') == b'ERR admin required'
    assert cmd(sigop, 'BOARDSET 2|3|all|member|Cycle|no') == b'ERR catalog syntax'
    assert cmd(sigop, 'BOARDSET 2|0|all|member|Moved|no') == b'ERR catalog syntax'
    assert cmd(sigop, 'BOARDSET 4|2|all|member|New|no') == b'BOARD UPDATED 4'
    assert cmd(sigop, 'BOARDSET 5|1|all|member|Outside|no') == b'ERR catalog syntax'
    assert cmd(sigop, 'BOARDSET 2|1|none|none|Locked|only sigop') == b'BOARD UPDATED 2'
    assert b'Locked' in cmd(sigop, 'BOARDINFO 2')
    assert read(sigop, article)[2] == 'original body\r\n'
    assert cmd(other, 'BOARD 2') == b'ERR board unavailable'
    assert cmd(sigop, 'BOARDSET 2|1|all|member|Second|restored') == b'BOARD UPDATED 2'
    assert cmd(sigop, 'BOARD 3').startswith(b'BOARD 3')
    assert cmd(sigop, f'HIDE {child}') == f'HIDDEN SAVED {child}'.encode()
    assert cmd(sigop, f'RESTORE {child}') == f'RESTORED {child}'.encode()
    assert cmd(sigop, 'RESETPASS 3') == b'ERR admin required'
    for text in ('SUSPEND 3', 'LEVEL 3 5', 'ANNOUNCE no', 'SHUTDOWN NOW CONFIRM'):
        assert cmd(sigop, text) == b'ERR admin required', text


def check_file_ownership(server, admin, owner, other, vault):
    ident = upload(server.port, 'owner')
    assert cmd(other, f'FILEDESC {ident} illegal') == b'ERR vault denied'
    assert cmd(other, f'FILEDELETE {ident} CONFIRM') == b'ERR vault denied'
    assert cmd(owner, f'FILEDESC {ident} owner edit') == f'FILE EDITED {ident}'.encode()
    assert cmd(admin, 'FILEBOARDSET -|member|none') == b'FILEBOARD UPDATED'
    assert cmd(owner, f'FILEDESC {ident} blocked') == b'ERR vault denied'
    assert cmd(owner, f'FILEDELETE {ident} CONFIRM') == b'ERR vault denied'
    assert cmd(admin, 'FILEBOARDSET -|member|member') == b'FILEBOARD UPDATED'
    peer = LineConnector('127.0.0.1', server.port, 'other', PASSWORD)
    try:
        receive(peer, ident)
        peer.complete_download(ident)
    finally:
        peer.close()
    assert counts(admin, ident) == 1
    assert cmd(owner, f'FILEDELETE {ident}') == b'ERR vault syntax'
    assert cmd(owner, f'FILEDELETE {ident} CONFIRM') == f'FILE DELETED {ident}'.encode()
    assert not (vault / f'{ident:08d}.bin').exists()
    assert counts(admin, ident) == 1
    assert cmd(owner, f'FILEDELETE {ident} CONFIRM') == f'FILE DELETED {ident}'.encode()
    assert cmd(admin, f'FILERESTORE {ident} CONFIRM') == b'ERR no file'


def check_password_reset(admin, owner, members):
    # Faster worker wakeups can reach this before the one-second
    # post-login credential throttle. Test authorization after it.
    time.sleep(1.05)
    reply = cmd(admin, 'RESETPASS 1')
    assert reply == b'ERR protected member', reply
    unchanged_size = members.stat().st_size
    assert cmd(admin, 'RESETPASS 3') == b'NEW PASSWORD'
    assert cmd(admin, NEW) == b'CONFIRM PASSWORD'
    assert cmd(admin, 'wrong-confirmation') == b'ERR password mismatch'
    assert members.stat().st_size == unchanged_size
    time.sleep(1.05)
    assert cmd(admin, 'RESETPASS 3') == b'NEW PASSWORD'
    assert cmd(admin, '/CANCEL') == b'CANCELLED'
    assert members.stat().st_size == unchanged_size
    assert cmd(owner, 'ACCOUNT') == b'ACCOUNT 3 owner'
    time.sleep(1.05)
    assert cmd(admin, 'RESETPASS 3') == b'NEW PASSWORD'
    assert cmd(admin, NEW) == b'CONFIRM PASSWORD'
    reset_offset = members.stat().st_size
    assert cmd(admin, NEW) == b'PASSWORD RESET 3'
    return reset_offset


def check_password_record(members, reset_offset):
    journal = members.read_bytes()
    assert NEW.encode() not in journal
    assert_password_record(journal[reset_offset : reset_offset + 128], 3, actor=1)


def check_authority_after_restart(binary, board, options, article):
    server = Server(binary, board, **options)
    sigop, owner = Client(server.port), Client(server.port)
    try:
        auth(sigop, 'sigop')
        auth(owner, 'owner', password=NEW)
        assert cmd(sigop, 'BOARD 2').startswith(b'BOARD 2')
        assert cmd(sigop, f'HIDE {article}').startswith(b'HIDDEN SAVED')
        assert cmd(owner, 'BOARD 2').startswith(b'BOARD 2')
        assert cmd(owner, f'READ {article}').startswith(b'HIDDEN ')
    finally:
        sigop.close()
        owner.close()
        server.close()


def check_idle_limits(binary, board, options):
    # Idle applies to guests, authenticated users, and unfinished secret input.
    server = Server(binary, board, **options, options=['--idle-seconds', '2'])
    client = Client(server.port)
    try:
        client.send(b'ECH')
        time.sleep(1.1)
        client.send(b'O active\n')
        assert client.line() == b'active'
        time.sleep(1.1)
        assert cmd(client, 'PING') == b'PONG'
        assert cmd(client, 'LOGIN owner') == b'PASSWORD'
        client.sock.settimeout(5)
        assert client.line() == b'BYE idle timeout'
        closed(client)
    finally:
        client.close()
        server.close()
    server = Server(binary, board, **options, options=['--idle-seconds', '0'])
    client = Client(server.port)
    try:
        time.sleep(2.3)
        assert cmd(client, 'PING') == b'PONG'
    finally:
        client.close()
        server.close()


def check_telnet_reset_and_help(binary, board, options):
    # Telnet reset never echoes the new secret; scoped help/menu must be visible.
    server = Server(binary, board, **options, menu=True, telnet=True, language='en')
    admin, sigop = Telnet(server.port), Telnet(server.port)
    try:
        for peer, name in ((admin, 'admin'), (sigop, 'sigop')):
            peer.until()
            peer.cmd('LOGIN ' + name, b'> ')
            peer.cmd(PASSWORD)
        sigop.cmd('BOARD 2')
        assert b'Board SIGOP' in sigop.cmd('MENU')
        assert b'HIDE' in sigop.cmd('HELP SIGOP')
        assert b'RESETPASS' not in sigop.cmd('MENU')
        sigop.cmd('BOARD 3')
        assert b'Board SIGOP' in sigop.cmd('MENU')
        time.sleep(1.05)
        result = admin.cmd('RESETPASS 4', b'> ')
        assert b'new password' in result, result
        assert NEW.encode() not in admin.cmd(NEW, b'> ')
        assert NEW.encode() not in admin.cmd(NEW)
        admin.cmd('LANG ja')
        time.sleep(1.05)
        assert '新しいパスワード'.encode() in admin.cmd('RESETPASS 3', b'> ')
        admin.cmd(NEW, b'> ')
        assert '再設定'.encode() in admin.cmd(NEW)
    finally:
        admin.close()
        sigop.close()
        server.close()


def check_truncated_journals(binary, board, members, admins):
    # Truncated role and credential journals must fail closed without rewriting.
    for path in (pathlib.Path(str(board) + '.sigops'), members):
        original = path.read_bytes()
        path.write_bytes(original[:-1])
        result = probe_startup(binary, board, members, admins=admins)
        assert result.returncode and path.read_bytes() == original[:-1]
        path.write_bytes(original)


def check_reset_write_failure(binary, board, members, admins):
    import fault_io as resource
    import signal

    original = members.read_bytes()
    limit = len(original) + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary,
        board,
        members=members,
        admins=admins,
        preexec_fn=size_limit,
        options=['--user-log', '-'],
    )
    admin = Client(server.port)
    try:
        auth(admin, 'admin')
        time.sleep(1.05)
        assert cmd(admin, 'RESETPASS 4') == b'NEW PASSWORD'
        assert cmd(admin, NEW) == b'CONFIRM PASSWORD'
        assert cmd(admin, NEW) == b'ERR member storage unavailable'
        assert cmd(admin, 'READ 1') == b'ERR member storage unavailable'
        assert cmd(admin, 'PING') == b'PONG'
    finally:
        admin.close()
        server.close()
    assert members.stat().st_size == limit
    result = probe_startup(binary, board, members)
    assert result.returncode and members.stat().st_size == limit
    print(
        'PASS stage59: reset short write fails closed; truncated credential/role journals refused'
    )


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='stage59-') as directory:
        root = pathlib.Path(directory)
        board = root / 'notes'
        members = root / 'members'
        admins = root / 'admins'
        vault = root / 'vault'
        prepare_accounts_and_vault(binary, board, members, admins, ctl, vault)
        options = dict(members=members, admins=admins, vault=vault)
        server = Server(binary, board, **options)
        admin, sigop, owner, other = [Client(server.port) for _ in range(4)]
        try:
            for conn, name in zip(
                (admin, sigop, owner, other), ('admin', 'sigop', 'owner', 'other')
            ):
                auth(conn, name)
            article, child = prepare_delegated_boards(admin, owner)
            check_sigop_assignment(admin, sigop)
            closed(sigop)
            sigop.close()
            sigop = Client(server.port)
            auth(sigop, 'sigop')
            check_sigop_scope(sigop, other, article, child)
            check_file_ownership(server, admin, owner, other, vault)
            reset_offset = check_password_reset(admin, owner, members)
            closed(owner)
            owner.close()
            owner = Client(server.port)
            auth(owner, 'owner', password=NEW)
            assert cmd(admin, 'SIGOP 2 NONE') == b'SIGOP SET 2 0'
            closed(sigop)
            sigop.close()
            sigop = Client(server.port)
            auth(sigop, 'sigop')
            assert cmd(sigop, 'BOARD 2').startswith(b'BOARD 2')
            assert cmd(sigop, f'HIDE {article}') == b'ERR admin required'
            assert cmd(admin, 'SIGOP 2 2') == b'SIGOP SET 2 2'
        finally:
            for peer in (admin, sigop, owner, other):
                peer.close()
            server.close()
        check_password_record(members, reset_offset)
        check_authority_after_restart(binary, board, options, article)
        check_idle_limits(binary, board, options)
        check_telnet_reset_and_help(binary, board, options)
        check_truncated_journals(binary, board, members, admins)
        if os.name == 'posix':
            check_reset_write_failure(binary, board, members, admins)
    print(
        'PASS stage59: ownership/policy, scoped SIGOP, revocation/restart, secret password reset and idle disconnect'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
