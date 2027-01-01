"""Real SSH v2 + simultaneous Telnet, against the ordinary shared BBS worker.

Run in existing Hosted Linux CI with libssh enabled. No LAN or production access.
"""

from contextlib import closing, contextmanager
from pathlib import Path
import hashlib
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
import paramiko
from connection_fixture import close_in_order, station_client
from door_fixture import assert_door_exited, write_python_door
from member_fixture import register_in_order
from test_board import Server
from test_runtime import Client as Raw
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from ssh_screen import Screen, MAIL_PROMPT, loopback_transport
from ssh_openssh import pty_ping


def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def reject(fn):
    try:
        fn()
    except (paramiko.SSHException, EOFError, OSError):
        return
    raise AssertionError('forbidden SSH request succeeded')


def closed(transport, reason, seconds=6):
    deadline = time.monotonic() + seconds
    while transport.is_active() and time.monotonic() < deadline:
        time.sleep(0.03)
    assert not transport.is_active(), reason


def check_door_resize(screen):
    def check_size(tag, width, height):
        # Match the response to this input, even when local echo is enabled.
        response = screen.cmd('size ' + tag, b'DOOR> ')
        expected = f'{tag}: PTY {width} {height}'.encode('ascii')
        assert expected in response.splitlines(), (expected, response[-400:])

    check_size('initial', 80, 24)
    for i, (width, height) in enumerate(((100, 30), (61, 19), (109, 37))):
        screen.channel.resize_pty(width=width, height=height)
        check_size(f'resize-{i}', width, height)

    # Only the invalid axis falls back, including changes to one axis at a time.
    screen.channel.resize_pty(width=241, height=37)
    check_size('wide', 80, 37)
    screen.channel.resize_pty(width=109, height=101)
    check_size('tall', 109, 24)
    screen.channel.resize_pty(width=109, height=37)
    check_size('restore', 109, 37)

    # More than one message-pump pass, followed by input on the same channel.
    for width in range(80, 92):
        screen.channel.resize_pty(width=width, height=31)
    check_size('burst', 91, 31)


def check_socket_flags(pid, ports):
    """Inspect established local BBS sockets and listeners in the Linux test runtime."""
    proc = Path('/proc') / str(pid)
    endpoints = {}
    for row in (proc / 'net/tcp').read_text().splitlines()[1:]:
        fields = row.split()
        port = int(fields[1].split(':')[1], 16)
        if port in ports and fields[3] in ('01', '0A'):
            endpoints[f'socket:[{fields[9]}]'] = (port, fields[3])
    checked = set()
    for descriptor in (proc / 'fd').iterdir():
        try:
            target = os.readlink(descriptor)
        except FileNotFoundError:
            continue  # Other runtime workers can close unrelated files during the scan.
        if target in endpoints:
            info = (proc / 'fdinfo' / descriptor.name).read_text()
            flags = int(re.search(r'^flags:\s+([0-7]+)$', info, re.M)[1], 8)
            assert flags & os.O_CLOEXEC, ('socket must close on exec', descriptor.name)
            checked.add(endpoints[target])
    assert checked == {(port, state) for port in ports for state in ('01', '0A')}, checked


def _write_member_keys(root, key):
    private = root / 'client-key'
    key.write_private_key_file(str(private))
    private.chmod(0o600)
    keys = root / 'member-keys'
    fingerprint = hashlib.sha256(key.asbytes()).hexdigest()
    keys.write_text(f'1 {fingerprint}\n')
    keys.chmod(0o600)
    return private, keys, fingerprint


def prepare_ssh_doors(root):
    game = root / 'game'
    write_python_door(
        game,
        '''import os,sys
print('SSH_DOOR_USER='+os.environ['LINER_USER'],flush=True)
print('SSH_DOOR_PID='+str(os.getpid()),flush=True)
print('DOOR> ',end='',flush=True)
for line in sys.stdin:
    if line.strip()=='quit':break
    if line.strip()=='crash':os._exit(17)
    w,h=os.get_terminal_size(0)
    tag = line.strip().partition(' ')[2]
    print('%s: PTY %d %d'%(tag,w,h),flush=True)
    print('DOOR> ',end='',flush=True)
''',
    )
    doors = root / 'doors'
    doors.write_text(f'1|0|30|{game}|{root}|SSH PTY test\n2|0|1|{game}|{root}|Timeout test\n')
    return doors


def create_member_accounts(binary, root):
    seed = Server(binary, root / 'notes', members=root / 'members')
    register_in_order(seed, ('alice', 'bob'))
    seed.close()


def mixed_server_options(ssh_port, host, keys, doors):
    options = [
        '--ssh-port',
        str(ssh_port),
        '--ssh-host-key',
        str(host),
        '--ssh-member-keys',
        str(keys),
        '--ssh-timeout',
        '3',
        '--ssh-attempts',
        '4',
        '--doors',
        str(doors),
        '--ui-policy',
        'MEMBERS',
        '--ui-allow',
        'rtbbs,mmm,mash,ktbbs,big-model,net-cock,vs,wwiv,erika-k',
    ]
    return options


def check_rejected_logins(connect, wrong_key, key):
    reject(lambda: connect(password='wrong-password'))
    reject(lambda: connect(name='missing'))
    reject(lambda: connect(public=wrong_key))
    reject(lambda: connect(name='bob', public=key))


def check_channel_charset(alice, telnet, connect, screen):
    assert '日本語'.encode() in alice.cmd('ECHO 日本語')
    choices = alice.cmd('CHARSET LIST')
    if os.environ.get('LINER_NOTES_REQUIRE_CHARSETS'):
        assert b'CP932' in choices, choices
    if b'CP932' in choices:
        assert b'CHARSET CP932' in alice.cmd('CHARSET CP932')
        encoded = '日本語①'.encode('cp932')
        alice.channel.sendall(b'ECHO ' + encoded[:1])
        alice.channel.sendall(encoded[1:] + b'\r')
        assert alice.until().count(encoded) >= 2
        assert '日本語'.encode() in telnet.cmd('ECHO 日本語')
        alice.cmd('CHARSET SAVE', b'CHARSET SAVED\r\n')
        alice.until()
        restored_transport = connect()
        restored = screen(restored_transport)
        assert b'CHARSET CP932\r\n' in restored.cmd('CHARSET')
        restored.cmd('CHARSET RESET', b'CHARSET SAVED DEFAULT\r\n')
        restored.until()
        restored_transport.close()
        assert b'CHARSET UTF-8' in alice.cmd('CHARSET UTF-8')
        print('PASS SSH CP932 channel text and independent Telnet UTF-8')


def check_shared_article_and_mail(alice, bob):
    alice.cmd('POST SSH article', b'Body > ')
    alice.cmd('SSH article body', b'Body > ')
    assert b'Saved article #1' in alice.cmd('.')
    assert b'SSH article body' in alice.cmd('READ 1')
    alice.cmd('RAW', b'RAW\r\n')
    alice.cmd('MAIL SEND bob ssh-mail', b'MAIL EDIT ')
    alice.channel.sendall(b'private SSH mail\r.\r')
    alice.until(b'MAIL SENT ')
    # Sending/reading mail retains the mail menu. Leave it before
    # restoring the main UI or starting a Door on either connection.
    alice.cmd('0', b'MAIL CLOSED\r\n')
    alice.cmd('MENU')
    # An unsolicited arrival notice redraws the MAIN prompt. It is
    # not the reply to MAIL READ: wait for the distinct mail prompt.
    mail = bob.cmd('MAIL READ 1', MAIL_PROMPT)
    assert b'Mail 1  From:alice To:bob ' in mail, mail[-1500:]
    assert b'Subject: ssh-mail\r\n' in mail, mail[-1500:]
    assert b'private SSH mail' in mail, mail[-1500:]
    assert b'End mail\r\n' in mail, mail[-1500:]
    bob.cmd('0')
    assert b'PONG' in alice.cmd('PING')
    assert b'PONG' in bob.cmd('PING')
    print('PASS SSH password/key account binding, UTF-8 and Telnet coexistence')


def check_rejected_requests(connect):
    # Restrictions apply after valid auth, not merely to anonymous clients.
    for request in (
        'exec',
        'sftp',
        'scp',
        'x11',
        'no-pty-shell',
        'zero-pty',
        'oversize-pty',
        'duplicate-pty',
    ):
        t = connect()
        ch = t.open_session(timeout=10)
        if request == 'exec':
            reject(lambda: ch.exec_command('id'))
        elif request == 'sftp':
            reject(lambda: ch.invoke_subsystem('sftp'))
        elif request == 'scp':
            reject(lambda: ch.exec_command('scp -t /tmp/ln-forbidden'))
        elif request == 'x11':
            reject(lambda: ch.request_x11(auth_cookie='00' * 16))
        elif request == 'duplicate-pty':
            ch.get_pty(term='xterm', width=80, height=24)
            reject(lambda: ch.get_pty(term='xterm', width=61, height=30))
        elif request == 'zero-pty':
            reject(lambda: ch.get_pty(width=0, height=24))
        elif request == 'oversize-pty':
            reject(lambda: ch.get_pty(width=65536, height=24))
        else:
            reject(ch.invoke_shell)
        t.close()


def check_channel_limits(t, screen, server):
    reject(lambda: t.open_channel('direct-tcpip', ('127.0.0.1', server.port), ('127.0.0.1', 1234)))
    reject(lambda: t.request_port_forward('127.0.0.1', 0))
    active_screen = screen(t)
    assert active_screen.channel.active and not active_screen.channel.closed
    reject(lambda: t.open_session(timeout=5))
    assert t.global_request('tcpip-forward', ('127.0.0.1', 0), wait=True) is None
    print('PASS exec, subsystem, forwarding, extra channel and shell-without-PTY denied')
    return active_screen


def check_startup_deadlines(connect, telnet):
    # Auth success alone must not remove the bounded shell-start deadline.
    for phase in ('authenticated', 'channel', 'pty'):
        idle = connect()
        if phase != 'authenticated':
            idle_channel = idle.open_session(timeout=10)
            if phase == 'pty':
                idle_channel.get_pty(width=80, height=24)
        closed(idle, 'SSH startup deadline bypassed at ' + phase)
        assert b'PONG' in telnet.cmd('PING')
    print('PASS authenticated/channel/PTY startup deadlines; Telnet remains responsive')


def check_openssh_compatibility(root, private, ssh_port, host):
    # Actual OpenSSH client interoperability and no command execution.
    common = [
        'ssh',
        '-F',
        '/dev/null',
        '-p',
        str(ssh_port),
        '-i',
        str(private),
        '-o',
        'IdentitiesOnly=yes',
        '-o',
        'BatchMode=yes',
        '-o',
        'StrictHostKeyChecking=yes',
        '-o',
        f'UserKnownHostsFile={root / "known_hosts"}',
    ]
    (root / 'known_hosts').write_text(
        f'[127.0.0.1]:{ssh_port} ' + host.with_suffix('.pub').read_text()
    )
    result = subprocess.run(common + ['alice@127.0.0.1', 'id'], capture_output=True, timeout=12)
    exec_diagnostics = {
        'returncode': result.returncode,
        'stderr': result.stderr[-4096:],
        'stdout': result.stdout[-1500:],
    }
    print('OpenSSH exec-denial diagnostics:', exec_diagnostics, flush=True)
    assert result.returncode != 0 and b'uid=' not in result.stdout, exec_diagnostics
    pty_ping(common + ['-tt', 'alice@127.0.0.1'])
    print('PASS OpenSSH via 80x24 PTY: BBS prompt and PING')


def wait_for_door_exit(pid, reason):
    assert_door_exited(pid, 0.1, reason)


def check_door_lifecycle(alice, bob):
    # PTY is supplied by existing Door machinery, including live resizing.
    output = alice.cmd('DOOR 1', b'DOOR> ')
    assert b'SSH_DOOR_USER=alice' in output
    check_door_resize(alice)
    assert b'Back to BBS' in alice.cmd('quit')
    alice.cmd('DOOR 1', b'DOOR> ')
    assert b'Back to BBS' in alice.cmd('crash')
    alice.cmd('DOOR 2', b'DOOR> ')
    assert b'Back to BBS' in alice.until()
    output = bob.cmd('DOOR 1', b'DOOR> ')
    pid = int(re.search(rb'SSH_DOOR_PID=(\d+)', output)[1])
    bob.channel.get_transport().close()
    wait_for_door_exit(pid, 'Door survived SSH disconnect')
    print('PASS Door return, crash, timeout, resize and disconnect cleanup')


def check_door_revocation(alice, connect, screen):
    # Core revocation must stop an already authenticated SSH Door too,
    # not merely deny the next password attempt.
    victim = screen(connect('bob'))
    output = victim.cmd('DOOR 1', b'DOOR> ')
    revoked_pid = int(re.search(rb'SSH_DOOR_PID=(\d+)', output)[1])
    alice.cmd('SUSPEND 2')
    closed(victim.channel.get_transport(), 'suspended SSH Door stayed connected')
    wait_for_door_exit(revoked_pid, 'Door survived account suspension')
    reject(lambda: connect('bob'))
    alice.cmd('RESUME 2')
    assert b'PONG' in screen(connect('bob')).cmd('PING')


def check_public_key_changes(keys, key, fingerprint, connect, screen):
    keys.write_text('')
    reject(lambda: connect(public=key))
    keys.write_text(f'1 {fingerprint}\n')
    keys.chmod(0o666)
    reject(lambda: connect(public=key))
    keys.chmod(0o600)
    assert b'PONG' in screen(connect()).cmd('PING')


def check_handshake_limits(ssh_port, telnet, transports):
    # Partial handshake has a finite deadline and cannot starve Telnet.
    with socket.create_connection(('127.0.0.1', ssh_port), timeout=8) as stalled:
        time.sleep(3.3)
        while stalled.recv(8192):
            pass
    assert b'PONG' in telnet.cmd('PING')
    limited = loopback_transport(ssh_port)
    transports.append(limited)
    limited.start_client(timeout=10)
    for _ in range(5):
        reject(lambda: limited.auth_password('alice', 'wrong-password'))
    deadline = time.monotonic() + 3
    while limited.is_active() and time.monotonic() < deadline:
        time.sleep(0.05)
    assert not limited.is_active(), 'authentication attempts were not bounded'
    print('PASS key removal/unsafe permissions, handshake deadline and attempt limit')


def check_mmm_and_mash(connect, screen):
    selected = connect('bob')
    mmm = screen(selected)
    mmm.cmd('UI mmm', b'UI preference saved.')
    mmm.until(b'MAIN>> ')
    selected.close()
    restored = connect('bob')
    mmm = screen(restored, b'MAIN>> ')
    mmm.cmd('games', b'GAMES>> ')
    assert b'SSH_DOOR_USER=bob' in mmm.cmd('1', b'DOOR> ')
    check_door_resize(mmm)
    assert b'SSH PTY test' in mmm.cmd('quit', b'GAMES>> ')
    mmm.cmd('.', b'MAIN>> ')
    switched = mmm.cmd('ui mash', b'UI preference saved.')
    assert b'MASH | Main' in switched, switched[-1500:]
    mmm.until(b'MAIN>> ')
    restored.close()
    selected = connect('bob')
    mash = screen(selected, b'MAIN>> ')
    assert b'Board map' in mash.cmd('?', b'MAIN>> ')
    assert b'SSH article body' in mash.cmd('open -b1 #1', b'OPEN> ')
    mash.channel.sendall(b'q')
    mash.until(b'NOTES>> ')
    mash.cmd('/', b'MAIN>> ')
    mash.cmd('6', b'OTHERS>> ')
    mash.cmd('4', b'GAMES>> ')
    assert b'SSH_DOOR_USER=bob' in mash.cmd('1', b'DOOR> ')
    assert b'SSH PTY test' in mash.cmd('quit', b'GAMES>> ')
    mash.cmd('.', b'MAIN>> ')
    mash.cmd('ui rtbbs', b'UI PREF SAVED rtbbs')
    mash.until()
    selected.close()
    assert b'PONG' in screen(connect('bob')).cmd('PING')


def enter_member_ui(connect, screen, ui, prompt):
    profile = screen(connect('bob'))
    profile.cmd('UI ' + ui, b'UI preference saved.')
    profile.until(prompt)
    return profile


def return_to_rtbbs_and_close(profile):
    profile.cmd('UI rtbbs', b'UI PREF SAVED rtbbs')
    profile.until()
    profile.channel.get_transport().close()


def check_ktbbs(connect, screen):
    kt = enter_member_ui(connect, screen, 'ktbbs', b'MAIN> ')
    kt.cmd('R 1', b'READ> ')
    assert b'SSH article body' in kt.cmd('I 1', b'ARTICLE> ')
    kt.channel.sendall(b'0')
    kt.until(b'READ> ')
    kt.cmd('0', b'MAIN> ')
    return_to_rtbbs_and_close(kt)


def check_big_model(connect, screen):
    big = enter_member_ui(connect, screen, 'big-model', b'BIG> ')
    big.cmd('B', b'SIG> ')
    big.cmd('1', b'BOARD> ')
    assert b'NUM ' in big.cmd('R', b'LIST> ')
    output = big.cmd('1', b'ARTICLE> ')
    assert b'00001' in output and b'SSH article body' in output, output
    big.cmd('/', b'BIG> ')
    return_to_rtbbs_and_close(big)


def check_net_cock(connect, screen):
    net = enter_member_ui(connect, screen, 'net-cock', b'Menu> ')
    initial = net.cmd('B #1', b'Read> ')
    assert b'SSH article' in initial and b'SSH article body' not in initial, initial
    assert b'SSH article body' in net.cmd('R', b'Read> ')
    net.cmd('Q', b'Menu> ')
    return_to_rtbbs_and_close(net)


def check_vs(connect, screen):
    vs = enter_member_ui(connect, screen, 'vs', b'VS> ')
    vs.cmd('B #1', b'Message> ')
    assert b'SSH article body' in vs.cmd('R 1', b'Read> ')
    vs.cmd('Q', b'Message> ')
    vs.cmd('Q', b'VS> ')
    return_to_rtbbs_and_close(vs)


def check_wwiv(connect, screen):
    wwiv_main = b'[1][General]: '
    wwiv = enter_member_ui(connect, screen, 'wwiv', wwiv_main)
    assert b'SSH article' in wwiv.cmd('ST', b'Read: ')
    assert b'SSH article body' in wwiv.cmd('1', b'Read: ')
    wwiv.cmd('Q', wwiv_main)
    assert b'PDS' in wwiv.cmd('T', b'(0)-(/): ')
    wwiv.cmd('Q', wwiv_main)
    wwiv.channel.resize_pty(width=60, height=24)
    assert b'WWIV / Liner Notes  [BBS]' in wwiv.cmd('?', wwiv_main)
    wwiv.cmd('.', b'GAMES>> ')
    assert b'SSH_DOOR_USER=bob' in wwiv.cmd('1', b'DOOR> ')
    wwiv.cmd('quit', b'GAMES>> ')
    wwiv.cmd('Q', wwiv_main)
    return_to_rtbbs_and_close(wwiv)


def check_erika_k(connect, screen):
    erika = enter_member_ui(connect, screen, 'erika-k', b'MAIN> ')
    erika.channel.resize_pty(width=60, height=24)
    assert b'Boards / Forums' in erika.cmd('BM', b'BOARD> ')
    assert b'SSH article body' in erika.cmd('BR 1', b'APPEND> ')
    erika.cmd('/', b'MAIN> ')
    assert b'Active connections' in erika.cmd('C', b'CALL> ')
    erika.cmd('.', b'MAIN> ')
    return_to_rtbbs_and_close(erika)


def check_user_log_restart(binary, root):
    # New connection records keep the existing durable USERLOG format readable.
    again = Server(binary, root / 'notes', members=root / 'members')
    with station_client(again, Raw) as client:
        auth(client, 'alice')
        client.send(b'PING\n')
        client.expect(b'PONG')


def check_shared_slots(survivors, connect, telnet, ssh_port):
    assert survivors[0].cmd('CONNECTIONS').count(b'  Connected ') == 4
    reject(connect)
    assert b'PONG' in telnet.cmd('PING')
    for survivor in survivors:
        assert b'PONG' in survivor.cmd('PING')
    survivors.pop().channel.get_transport().close()

    def wait_count(count):
        # Observe close processing on a surviving authenticated channel,
        # without racing connection retries or changing the limit.
        deadline = time.monotonic() + 6
        while survivors[0].cmd('CONNECTIONS').count(b'  Connected ') != count:
            assert time.monotonic() < deadline, 'SSH connection slot was not released'
            time.sleep(0.03)

    wait_count(3)
    for _ in range(3):
        with socket.create_connection(('127.0.0.1', ssh_port), timeout=6) as aborted:
            with aborted.makefile('rb') as banner:
                assert banner.readline(256).startswith(b'SSH-2.0-')
        wait_count(3)


def check_password_only_login(connect, screen, transports):
    try:
        connect(password='wrong-password')
    except paramiko.AuthenticationException:
        assert not transports[-1].is_authenticated()
    else:
        raise AssertionError('incorrect member password accepted')
    assert b'PONG' in screen(connect()).cmd('PING')


def _close_ssh_server(transports, server, forbidden, auth_log_only):
    # Preserve connection order and still reap the runtime if a client close fails.
    try:
        close_in_order(transports)
    finally:
        with server.observe_exit() as proc:
            proc.terminate()
            _, errors = proc.communicate(timeout=10)
        assert proc.returncode == 0, errors
        assert PASSWORD not in errors and forbidden not in errors, 'credential leaked'
        if auth_log_only:
            assert all(line.startswith('SSH auth ') for line in errors.splitlines()), errors


@contextmanager
def _ssh_clients(server, ssh_port, host, forbidden, *, auth_log_only=False):
    """Keep each server's endpoint and cleanup list bound to its own connector."""
    transports = []

    def connect(name='alice', password=PASSWORD, public=None):
        t = loopback_transport(ssh_port)
        transports.append(t)
        t.start_client(timeout=10)
        # Verify the dedicated host key, never trust arbitrary remote hosts.
        expected = (host.with_suffix('.pub')).read_text().split()[1]
        assert t.get_remote_server_key().get_base64() == expected
        if public is not None:
            t.auth_publickey(name, public)
        else:
            t.auth_password(name, password, fallback=False)
        assert t.is_authenticated()
        return t

    def screen(t, marker=b'] > '):
        ch = t.open_session(timeout=10)
        ch.get_pty(term='xterm', width=80, height=24)
        ch.invoke_shell()
        s = Screen(ch)
        s.until(marker)
        return s

    try:
        yield transports, connect, screen
    finally:
        _close_ssh_server(transports, server, forbidden, auth_log_only)


def _check_capped_server(binary, root, admins, options, host, ssh_port, fingerprint):
    # A small configured cap is shared by Telnet and SSH, including clients
    # that disconnect mid-handshake. No host-wide connection flood is used.
    limits = root / 'limits'
    limits.write_text('connections=4\n')
    server = Server(
        binary,
        root / 'notes',
        members=root / 'members',
        telnet=True,
        menu=True,
        language='en',
        admins=admins,
        options=options + ['--limits', str(limits)],
    )
    with (
        _ssh_clients(server, ssh_port, host, fingerprint) as (_, connect, screen),
        closing(Telnet(server.port)) as telnet,
    ):
        telnet.until()
        survivors = [screen(connect()) for _ in range(3)]
        check_shared_slots(survivors, connect, telnet, ssh_port)
        replacement = screen(connect())
        assert b'PONG' in replacement.cmd('PING')
        print('PASS shared four-connection cap, aborted handshakes and SSH slot reuse')


def _check_password_server(binary, root, host):
    # A dedicated server host key is required, but members need no key file.
    # Exercise the password-only configuration independently of the mixed suite.
    ssh_port = port()
    server = Server(
        binary,
        root / 'notes',
        members=root / 'members',
        telnet=True,
        menu=True,
        language='en',
        options=['--ssh-port', str(ssh_port), '--ssh-host-key', str(host)],
    )
    with _ssh_clients(server, ssh_port, host, 'wrong-password') as (transports, connect, screen):
        check_password_only_login(connect, screen, transports)
    print('PASS SSH password-only member login, wrong password rejected, PTY PONG')


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='ln-ssh-') as tmp:
        root = Path(tmp)
        host = root / 'host'
        subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(host)], check=True)
        key = paramiko.RSAKey.generate(2048)
        wrong_key = paramiko.RSAKey.generate(2048)
        private, keys, fingerprint = _write_member_keys(root, key)
        admins = root / 'admins'
        admins.write_text('1\n')
        doors = prepare_ssh_doors(root)
        create_member_accounts(binary, root)
        ssh_port = port()
        options = mixed_server_options(ssh_port, host, keys, doors)
        vault = root / 'vault'
        subprocess.run(
            [str(Path(binary).with_name("vaultctl")), "init", str(vault)],
            check=True,
            capture_output=True,
        )
        server = Server(
            binary,
            root / 'notes',
            members=root / 'members',
            admins=admins,
            telnet=True,
            menu=True,
            language='en',
            vault=vault,
            options=options,
        )
        with (
            _ssh_clients(server, ssh_port, host, fingerprint, auth_log_only=True) as (
                transports,
                connect,
                screen,
            ),
            closing(Telnet(server.port)) as telnet,
        ):
            telnet.until()
            check_rejected_logins(connect, wrong_key, key)
            alice = screen(connect())
            bob = screen(connect('bob'))
            key_login = screen(connect(public=key))
            assert b'PONG' in alice.cmd('PING')
            assert b'PONG' in bob.cmd('PING')
            assert b'PONG' in telnet.cmd('PING')
            if sys.platform.startswith('linux'):
                check_socket_flags(server.proc.pid, {server.port, ssh_port})
            check_channel_charset(alice, telnet, connect, screen)
            assert b'alice' in key_login.cmd('ACCOUNT')
            check_shared_article_and_mail(alice, bob)

            check_rejected_requests(connect)
            t = connect()
            # Retain the open session until the mixed-client checks have finished.
            _open_screen = check_channel_limits(t, screen, server)
            check_startup_deadlines(connect, telnet)

            check_openssh_compatibility(root, private, ssh_port, host)
            check_door_lifecycle(alice, bob)
            check_door_revocation(alice, connect, screen)
            check_public_key_changes(keys, key, fingerprint, connect, screen)
            check_handshake_limits(ssh_port, telnet, transports)

            check_mmm_and_mash(connect, screen)
            check_ktbbs(connect, screen)
            check_big_model(connect, screen)
            check_net_cock(connect, screen)
            check_vs(connect, screen)
            check_wwiv(connect, screen)
            check_erika_k(connect, screen)
            print('PASS SSH shared articles and UI selection, including WWIV and Erika-K')
        check_user_log_restart(binary, root)
        _check_capped_server(binary, root, admins, options, host, ssh_port, fingerprint)
        _check_password_server(binary, root, host)
    print('SSH integration passed')


if __name__ == '__main__':
    run(sys.argv[1])
