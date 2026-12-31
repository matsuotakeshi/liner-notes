"""Actual lrzsz over the runtime Telnet menu; no password in the helper."""

from concurrent.futures import ThreadPoolExecutor
from test_zmodem_workflows import spool_contents
import hashlib
import os
import pathlib
import select
import shlex
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from transfer_connectors import LineConnector


MMM_MAIN = b'MAIN>> '
MMM_LOGIN = b'LOGIN>> '
MMM_EDITOR = b'Editor>> '
PERSONAL_READY = b'10240 bytes).\r\n'
PERSONAL_RECEIVED = b'Personal file received.'
PERSONAL_PRESERVED = b'Existing text kept.'
CANCEL_TRANSFER = b'\x18' * 8 + b'\x08' * 8


def _drain_peer_output(peer_output, output_open, send):
    # Drain the final OO/ack bytes emitted immediately before process exit.
    while output_open and select.select([peer_output], [], [], 0.05)[0]:
        data = os.read(peer_output, 65536)
        if not data:
            break
        send(data)


def _wait_for_transfer_reply(c, prompt, deadline_seconds, publication_seconds):
    # A successful peer exit precedes hashing, publishing and the
    # terminal reply. Bound that separate phase even with progress.
    if isinstance(c, Telnet):
        previous = c.sock.gettimeout()
        finish = time.monotonic() + (
            deadline_seconds if publication_seconds is None else publication_seconds
        )
        try:
            while prompt not in c.buf:
                remaining = finish - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError('publication deadline')
                c.sock.settimeout(min(remaining, 120))
                c.receive()
        finally:
            c.sock.settimeout(previous)
    output = c.until(prompt)
    return output


def _relay_peer(c, proc, peer_input, peer_output, pending, send, *, deadline, send_rate):
    """Relay bytes until the peer exits and return any unread reply to the terminal."""
    input_open = output_open = True
    while proc.poll() is None:
        if time.monotonic() > deadline:
            raise AssertionError('peer timed out')
        readers = [peer_output, c.sock] if output_open else [c.sock]
        writers = [peer_input] if input_open and pending else []
        reads, writes, _ = select.select(readers, writers, [], 0.02)
        if peer_input in writes:
            try:
                n = os.write(peer_input, pending)
                del pending[:n]
            except BlockingIOError:
                pass
            except BrokenPipeError:
                input_open = False
        if peer_output in reads:
            data = os.read(peer_output, 65536)
            if data:
                send(data)
                if send_rate:
                    time.sleep(len(data) / send_rate)
            else:
                output_open = False
        if c.sock in reads:
            c.receive()
            pending.extend(c.buf)
            c.buf = b''
    _drain_peer_output(peer_output, output_open, send)
    c.buf = bytes(pending) + c.buf


def transfer(
    c,
    executable,
    args,
    directory,
    base_options=None,
    prompt=b'] > ',
    deadline_seconds=40,
    send_rate=None,
    escape_iac=True,
    publication_seconds=None,
):
    def send(data):
        c.send(data.replace(b'\xff', b'\xff\xff') if escape_iac else data)

    wire_start = len(c.wire)  # Exclude login traffic from synthetic failure evidence.
    # A shared socketpair can reset on read if lsz exits with unread input.
    # Independent pipes keep the final protocol bytes readable in that case.
    proc = subprocess.Popen(
        [executable]
        + (
            ['--binary', '--quiet', '--escape', '--syslog=off']
            if base_options is None
            else base_options
        )
        + args,
        cwd=directory,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    peer_input = proc.stdin.fileno()
    peer_output = proc.stdout.fileno()
    os.set_blocking(peer_input, False)
    pending = bytearray(c.buf)
    c.buf = b''
    deadline = time.monotonic() + deadline_seconds
    try:
        _relay_peer(
            c, proc, peer_input, peer_output, pending, send, deadline=deadline, send_rate=send_rate
        )
        error = proc.stderr.read()
        try:
            output = _wait_for_transfer_reply(c, prompt, deadline_seconds, publication_seconds)
        except (TimeoutError, AssertionError) as failure:
            raise AssertionError(
                (
                    'BBS response missing after transfer',
                    proc.returncode,
                    c.buf[-2048:],
                    error[-2048:],
                    c.wire[wire_start:][-2048:],
                )
            ) from failure
        return proc.returncode, output, error
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        proc.stdin.close()
        proc.stdout.close()
        proc.stderr.close()


def check_personal_text(bob, receive, view):
    assert b'pfile' in bob.cmd('pfile -?', MMM_MAIN).lower()
    code, output, error = receive(bob, 'personal.txt', '一行目\nsecond\rthird'.encode())
    assert code == 0 and PERSONAL_RECEIVED in output, (code, output, error)
    assert '一行目\r\nsecond\r\nthird\r\n'.encode() in view(bob)
    exact = (b'a' * 78 + b'\r\n') * 128
    code, output, error = receive(bob, 'personal-limit.txt', exact)
    assert len(exact) == 10240 and code == 0 and PERSONAL_RECEIVED in output, (code, output, error)
    assert exact in view(bob)

    for data in (exact + b'x', (b'a' * 78 + b'\n') * 129, b'bad\xff', b'bad\x00', b'bad\x1b[2J'):
        _, output, _ = receive(bob, 'personal-invalid.txt', data)
        assert PERSONAL_PRESERVED in output and exact in view(bob)

    bob.cmd('pfile -b', PERSONAL_READY)
    # During binary ownership, UI commands are wire data and cannot switch adapters.
    bob.send(b'UI rtbbs\r\n' + CANCEL_TRANSFER)
    assert PERSONAL_PRESERVED in bob.until(MMM_MAIN) and exact in view(bob)


def check_personal_binary(bob, receive, view, receiver, target, spool):
    # Explicit binary mode must not normalize CR/LF, parse terminal controls
    # or truncate at NUL. A failed replacement leaves the same bytes readable.
    binary = bytes(range(256)) * 40
    code, output, error = receive(bob, 'personal.bin', binary, 'pfile -bin')
    assert code == 0 and b'Binary file.' in output, (code, output, error)
    assert b'10240 / 10240' in bob.cmd('pfile', MMM_MAIN)
    _, output, _ = receive(bob, 'too-large.bin', binary + b'x', 'pfile -bin')
    assert b'Personal file unchanged.' in output, output
    assert b'Binary file.' in view(bob)
    bob.cmd('pfile -get', b'Receive personal.bin via ZMODEM.\r\n')
    code, output, error = transfer(
        bob, receiver, ['--restricted', '--protect'], target, prompt=MMM_MAIN
    )
    assert code == 0 and b'Personal file sent.' in output, (code, output, error)
    assert (target / 'personal.bin').read_bytes() == binary
    assert not spool_contents(spool)
    print('PASS: personal binary round trip, full 10 KiB and failed replacement')


def check_concurrent_personal_files(alice, bob, receive, view):
    with ThreadPoolExecutor(max_workers=2) as pool:
        results = [
            pool.submit(receive, alice, 'personal-first.txt', b'personal note'),
            pool.submit(receive, bob, 'personal-second.txt', b'other member'),
        ]
        for result in results:
            code, output, error = result.result()
            assert code == 0 and PERSONAL_RECEIVED in output, (code, output, error)
    assert b'personal note' in view(alice) and b'other member' not in view(alice)
    assert b'other member' in view(bob) and b'personal note' not in view(bob)


def check_personal_imports(alice):
    alice.cmd('post #1', b'Title> ')
    alice.cmd('Personal import', b'Text> ')
    alice.cmd('.', MMM_EDITOR)
    alice.cmd('g', MMM_EDITOR)
    assert b'personal note' in alice.cmd('p', MMM_EDITOR)
    saved = alice.cmd('w', b'NOTES>> ')
    assert b'Saved #' in saved, saved
    alice.cmd('/', MMM_MAIN)

    alice.cmd('mail', b'MAIL>> ')
    alice.cmd('send bob', b'Title> ')
    alice.cmd('Personal import', b'Text> ')
    alice.cmd('.', MMM_EDITOR)
    alice.cmd('g', MMM_EDITOR)
    assert b'personal note' in alice.cmd('p', MMM_EDITOR)
    assert b'Mail sent' in alice.cmd('w', b'MAIL>> ')
    alice.cmd('.', MMM_MAIN)


def check_personal_protocols(alice, receive, view, spool):
    alice.cmd('filer', b'FILER>> ')
    assert b'personal-first.txt' not in alice.cmd('list', b'FILER>> ')
    assert b'Protocol: text' in alice.cmd('protocol text', b'FILER>> ')
    alice.cmd('.', MMM_MAIN)
    assert b'cannot receive' in alice.cmd('pfile -b', MMM_MAIN)

    alice.cmd('filer', b'FILER>> ')
    alice.cmd('protocol xmodem', b'FILER>> ')
    alice.cmd('.', MMM_MAIN)
    assert b'byte' in alice.cmd('pfile -b', MMM_MAIN)
    xtext = b'xmodem text'
    code, output, error = receive(
        alice, 'personal-x.txt', xtext, f'pfile -b {len(xtext)}', ('--xmodem',)
    )
    assert code == 0 and PERSONAL_RECEIVED in output, (code, output, error)
    assert xtext + b'\r\n' in view(alice)

    alice.cmd('filer', b'FILER>> ')
    alice.cmd('protocol ymodem', b'FILER>> ')
    alice.cmd('.', MMM_MAIN)
    code, output, error = receive(
        alice, 'personal-y.txt', b'ymodem text', sender_args=('--ymodem',)
    )
    assert code == 0 and PERSONAL_RECEIVED in output, (code, output, error)
    assert b'ymodem text\r\n' in view(alice)

    alice.cmd('filer', b'FILER>> ')
    alice.cmd('protocol zmodem', b'FILER>> ')
    alice.cmd('.', MMM_MAIN)
    code, output, error = receive(alice, 'personal-empty.txt', b'')
    assert code == 0 and PERSONAL_RECEIVED in output, (code, output, error)
    assert b'ymodem text' not in view(alice)
    assert b'0 / 10240' in alice.cmd('pfile', MMM_MAIN)
    assert not spool_contents(spool)


def check_disconnect_cleanup(server, bob, spool):
    bob.cmd('pfile -b', PERSONAL_READY)
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline and not spool_contents(spool):
        time.sleep(0.02)
    assert spool_contents(spool), 'personal receive never opened staging'
    bob.close()
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline and spool_contents(spool):
        time.sleep(0.02)
    assert not spool_contents(spool)
    with_client = Telnet(server.port)
    try:
        with_client.until()
        with_client.cmd('login bob', b'Password (8-128 bytes)> ')
        with_client.cmd(PASSWORD, MMM_MAIN)
        assert b'0 / 10240' in with_client.cmd('pfile', MMM_MAIN)
    finally:
        with_client.close()


def personal_file_checks(server, bob, sender, source, spool, receiver, target):
    def receive(client, name, data, command='pfile -b', sender_args=()):
        (source / name).write_bytes(data)
        client.cmd(command, PERSONAL_READY)
        return transfer(client, sender, [*sender_args, '--', name], source, prompt=MMM_MAIN)

    def view(client):
        return client.cmd('pfile -t', MMM_MAIN)

    def login(client, name):
        client.until()
        client.cmd('LOGIN ' + name, b'> ')
        client.cmd(PASSWORD)
        client.cmd('UI mmm', b'UI preference saved.')
        client.until(MMM_MAIN)

    check_personal_text(bob, receive, view)
    check_personal_binary(bob, receive, view, receiver, target, spool)
    alice = Telnet(server.port)
    try:
        login(alice, 'alice')
        assert b'Receive with -bin' in alice.cmd('pfile -get', MMM_MAIN)
        check_concurrent_personal_files(alice, bob, receive, view)
        check_personal_imports(alice)
        check_personal_protocols(alice, receive, view, spool)
        check_disconnect_cleanup(server, bob, spool)
        assert PERSONAL_RECEIVED in receive(alice, 'personal-logout.txt', b'wipe at logout')[1]
        alice.cmd('logout', MMM_LOGIN)
        assert b'Login required' in alice.cmd('pfile -b', MMM_LOGIN)
        alice.cmd('login bob', b'Password> ')
        alice.cmd(PASSWORD, MMM_MAIN)
        assert b'0 / 10240' in alice.cmd('pfile', MMM_MAIN)
    finally:
        alice.close()


def ssh_personal_check(binary, root, data, members, helper, spool, sender, source):
    from ssh_screen import Screen, loopback_transport
    from test_ssh_transport import port

    class BinaryScreen(Screen):
        def __init__(self, channel):
            super().__init__(channel)
            self.sock = channel
            self.wire = b''

        def send(self, data):
            self.channel.sendall(data)

        def receive(self):
            data = self.channel.recv(8192)
            assert data, 'unexpected SSH EOF'
            self.buf += data
            self.wire += data

    host = root / 'pfile-ssh-host'
    subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(host)], check=True)
    ssh_port = port()
    # No vault or mail transfer state is needed for the private receive.
    options = [
        '--ui-default',
        'mmm',
        '--ui-allow',
        'mmm',
        '--ssh-port',
        str(ssh_port),
        '--ssh-host-key',
        str(host),
    ]
    server = Server(
        binary,
        data,
        members=members,
        zhelper=helper,
        menu=True,
        telnet=True,
        language='en',
        options=options,
    )
    transport = None
    try:
        transport = loopback_transport(ssh_port)
        transport.start_client(timeout=10)
        assert (
            transport.get_remote_server_key().get_base64()
            == host.with_suffix('.pub').read_text().split()[1]
        )
        transport.auth_password('alice', PASSWORD)
        server.expected_errors.append('SSH auth accepted slot=0')
        channel = transport.open_session(timeout=10)
        channel.get_pty(term='xterm', width=80, height=24)
        channel.invoke_shell()
        session = BinaryScreen(channel)
        main = b'MAIN>> '
        session.until(main)
        assert b'0 / 10240' in session.cmd('pfile', main)
        name = 'personal-ssh.txt'
        (source / name).write_bytes('SSHで受信\n'.encode())
        session.cmd('pfile -b', b'10240 bytes).\r\n')
        code, output, error = transfer(
            session, sender, ['--', name], source, prompt=main, escape_iac=False
        )
        assert code == 0 and b'Personal file received.' in output, (code, output, error)
        assert 'SSHで受信\r\n'.encode() in session.cmd('pfile -t', main)
        assert not spool_contents(spool)
    finally:
        if transport is not None:
            transport.close()
        server.close()


def zmodem_host_command(script, receiver, sender, spool, *, timeout):
    return shlex.join(
        [
            sys.executable,
            str(script),
            '--receiver',
            receiver,
            '--sender',
            sender,
            '--spool-root',
            str(spool),
            '--timeout',
            str(timeout),
        ]
    )


def install_zmodem_host(helper, script, receiver, sender, spool, *, encoding, timeout=5):
    command = zmodem_host_command(script, receiver, sender, spool, timeout=timeout)
    helper.write_text('#!/bin/sh\nexec ' + command + ' -- "$@"\n', encoding=encoding)
    helper.chmod(0o700)


def write_transfer_helper(workdir, root, receiver, sender, spool, *, timeout=5):
    helper = workdir / 'helper'
    install_zmodem_host(
        helper,
        root / 'scripts/zmodem_host.py',
        receiver,
        sender,
        spool,
        encoding=None,
        timeout=timeout,
    )
    return helper


def register_users(binary, data, members, vault):
    bbs = Server(binary, data, members=members, vault=vault)
    alice, bob = Client(bbs.port), Client(bbs.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
    finally:
        alice.close()
        bob.close()
        bbs.close()


def begin_menu_upload(terminal, description):
    terminal.cmd('U', b'> ')
    terminal.cmd('ZMODEM', b'> ')
    terminal.cmd(description, b'1 GiB.\r\n')


def check_file_round_trips(terminal, sender, receiver, source, target, api, downloaded, spool):
    for n, payload in enumerate(
        [bytes(range(256)) * 257 + b'\r\n\0\xff\x1b[2J', b'', b'UTF-8 filename']
    ):
        name = f'payload-{n}.bin' if n < 2 else '日本語 ファイル.bin'
        (source / name).write_bytes(payload)
        begin_menu_upload(terminal, 'test-description')
        code, out, err = transfer(terminal, sender, ['--', name], source)
        assert code == 0 and b'published' in out, (code, out, err)
        ident = n + 1
        assert api.info(ident) == (len(payload), hashlib.sha256(payload).hexdigest())
        terminal.cmd(str(ident), b'0:back > ')
        terminal.cmd('Z', b'1 GiB.\r\n')
        code, out, err = transfer(
            terminal, receiver, ['--restricted', '--protect'], target, prompt=b'0:back > '
        )
        terminal.cmd('0')
        assert code == 0 and b'sent (' in out, (code, out, err)
        assert (target / name).read_bytes() == payload
        assert downloaded(ident) == 1
        assert b'PONG' in terminal.cmd('PING')
    assert not spool_contents(spool)


def check_batch_receipts(terminal, receiver, source, workdir, downloaded, failed, spool):
    batch_target = workdir / 'batch-target'
    batch_target.mkdir()
    for ident in [1, 2, 3, 1]:
        assert b'Selected' in terminal.cmd('BATCH ADD ' + str(ident))
    assert b'3 files: 1,2,3' in terminal.cmd('BATCH LIST')
    terminal.cmd('BATCH REMOVE 2')
    terminal.cmd('BATCH ADD 2')
    terminal.cmd('BATCH SEND', b'16 GiB total.\r\n')
    code, out, err = transfer(terminal, receiver, ['--restricted', '--protect'], batch_target)
    assert code == 0 and b'Batch sent: 3 files' in out, (code, out, err)
    for path in source.iterdir():
        assert (batch_target / path.name).read_bytes() == path.read_bytes()
    assert [downloaded(i) for i in (1, 2, 3)] == [2, 2, 2]
    assert b'BATCH COMPLETE' in terminal.cmd('BATCH SEND')
    terminal.cmd('BATCH CLEAR')
    for ident in (1, 2, 3):
        terminal.cmd('BATCH ADD ' + str(ident))
    terminal.cmd('BATCH SEND', b'16 GiB total.\r\n')
    code, out, err = transfer(terminal, receiver, ['--restricted', '--protect'], batch_target)
    assert failed(out)
    terminal.cmd('BATCH SEND', b'16 GiB total.\r\n')
    terminal.send(CANCEL_TRANSFER)
    assert failed(terminal.until())
    assert [downloaded(i) for i in (1, 2, 3)] == [2, 2, 2]  # skip/cancel must never count
    assert b'Selected 0' in terminal.cmd('BATCH CLEAR')
    assert b'BATCH ADD/REMOVE' in terminal.cmd('BATCH SEND')
    assert not spool_contents(spool)


def check_failed_transfers(terminal, receiver, sender, source, target, failed, spool):
    terminal.cmd('D 1', b'1 GiB.\r\n')
    code, out, err = transfer(terminal, receiver, ['--restricted', '--protect'], target)
    assert failed(out)
    begin_menu_upload(terminal, '')
    terminal.send(CANCEL_TRANSFER)
    assert failed(terminal.until())
    assert not spool_contents(spool)
    begin_menu_upload(terminal, '')
    code, out, err = transfer(terminal, sender, ['--', 'payload-0.bin', 'payload-1.bin'], source)
    assert failed(out)
    assert not spool_contents(spool)


def check_talk_during_transfer(terminal, api, bbs):
    # A private-talk attempt while the engine owns the wire is refused.
    api.protocol.send('ONLINE')
    talk_connection = None
    for _ in range(32):
        row = api.protocol.line()
        if row == b'CHAT END':
            break
        if row.startswith(b'CHAT WHO ') and b'bob' in row:
            talk_connection = int(row.split()[2])
    assert talk_connection
    begin_menu_upload(terminal, '')
    api.protocol.request(
        'TALK ' + str(talk_connection), lambda reply: reply.startswith(b'CHAT TALK OPEN ')
    )
    api.protocol.request(
        '/SAY secret-during-transfer', lambda reply: reply.startswith(b'CHAT ERROR target')
    )
    api.protocol.request('//', lambda reply: reply == b'TALK CLOSED')
    bbs.expected_errors.append('ZMODEM failure: TIMEOUT')
    out = terminal.until()
    assert (
        b'Transfer timed out' in out and b'secret-during-transfer' not in out
    )  # configured engine timeout
    assert b'PONG' in terminal.cmd('PING')


def check_engine_limit(terminal, bbs, failed):
    # The global cap is checked before launching a ninth engine.
    waiting = []
    try:
        for _ in range(8):
            peer = Telnet(bbs.port)
            waiting.append(peer)
            peer.until()
            peer.cmd('LOGIN bob', b'> ')
            peer.cmd(PASSWORD)
        for peer in waiting:
            peer.cmd('ZUPLOAD', b'1 GiB.\r\n')
        begin_menu_upload(terminal, '')
        assert failed(terminal.until())
        for peer in waiting:
            peer.send(CANCEL_TRANSFER)
        for peer in waiting:
            assert failed(peer.until())
    finally:
        for peer in waiting:
            peer.close()


def check_hidden_download(terminal, api, failed):
    assert b'test-description' in terminal.cmd('FILE 1')
    assert b'payload-0' in terminal.cmd('S payload-0')
    terminal.cmd('C')
    terminal.cmd('0')
    api.protocol.request('FILEHIDE 1 CONFIRM', lambda reply: reply == b'FILE HIDDEN 1')
    terminal.cmd('ZDOWNLOAD 1', b'1 GiB.\r\n')
    assert failed(terminal.until())
    terminal.cmd('LANG ja')
    assert '保管庫'.encode() in terminal.cmd('VAULT')
    terminal.cmd('0')


def check_board_uploads(terminal, ctl, vault, sender, source, failed, spool):
    # Board-targeted reception is private from the first publication event.
    for path, read, write in [
        ('-', 'member', 'member'),
        ('private', 'member', 'none'),
        ('private/docs', 'member', 'member'),
    ]:
        subprocess.run(
            [ctl, 'board-set', str(vault), path, read, write],
            check=True,
            capture_output=True,
        )
    terminal.cmd('LANG en')
    terminal.cmd('VAULT')
    assert b'private/docs' in terminal.cmd('FILEBOARDS')
    terminal.cmd('UIN private/docs|board description', b'1 GiB.\r\n')
    code, out, err = transfer(terminal, sender, ['--', 'payload-0.bin'], source)
    assert code == 0 and b'published' in out, (code, out, err)
    assert b'payload-0.bin' in terminal.cmd('FILESIN private')
    terminal.cmd('UIN private|denied', b'1 GiB.\r\n')
    assert failed(terminal.until())
    assert not spool_contents(spool)
    terminal.cmd('0')
    terminal.cmd('LANG ja')


def check_mmm_transfers(bbs, sender, receiver, source, target, spool, downloaded):
    # Exercise the same native helpers with the independent MMM menu.
    mmm = Telnet(bbs.port)
    try:
        mmm.until()
        mmm.cmd('LOGIN bob', b'> ')
        mmm.cmd(PASSWORD)
        mmm.cmd('UI mmm', b'UI preference saved.')
        mmm.until(b'MAIN>> ')
        mmm.cmd('filer', b'FILER>> ')
        payload = bytes(range(256)) * 8
        name = 'mmm-zmodem.bin'
        (source / name).write_bytes(payload)
        mmm.cmd('put MMM transfer', b'1 GiB.\r\n')
        code, out, err = transfer(mmm, sender, ['--', name], source, prompt=b'FILER>> ')
        assert code == 0 and b'Transfer complete' in out, (code, out, err)
        row = next(row for row in mmm.cmd('list', b'FILER>> ').splitlines() if name.encode() in row)
        ident = int(row.split()[0].lstrip(b'#'))
        mmm.cmd(f'get {ident}', b'1 GiB.\r\n')
        code, out, err = transfer(
            mmm, receiver, ['--restricted', '--protect'], target, prompt=b'FILER>> '
        )
        assert code == 0 and b'Transfer complete' in out, (code, out, err)
        assert (target / name).read_bytes() == payload
        assert downloaded(ident) == 1
        mmm.cmd('.', b'MAIN>> ')
        personal_file_checks(bbs, mmm, sender, source, spool, receiver, target)
    finally:
        mmm.close()


def check_revoked_connection(terminal, api, rights):
    # Authorization changes close the bound transfer; no partial upload becomes public.
    terminal.cmd('ZUPLOAD', '1GiBまで。\r\n'.encode())
    api.protocol.request(
        'LEVEL 2 1' if rights else 'SUSPEND 2',
        lambda reply: reply.startswith(b'RIGHTS' if rights else b'SUSPENDED'),
    )
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if not terminal.sock.recv(4096):
            break
    else:
        raise AssertionError('revoked connection did not close')


def run(binary, ctl, receiver, sender, rights=False):
    def failed(output):
        if b'Transfer timed out' in output:
            bbs.expected_errors.append('ZMODEM failure: TIMEOUT')
            return True
        return b'failed or cancelled' in output

    binary, ctl, receiver, sender = [
        str(pathlib.Path(executable).resolve()) for executable in (binary, ctl, receiver, sender)
    ]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='zmenu-') as directory:
        workdir = pathlib.Path(directory)
        vault = workdir / 'vault'
        data = workdir / 'bbs'
        members = workdir / 'members'
        spool = workdir / 'spool'
        spool.mkdir(mode=0o700)
        source = workdir / 'source'
        source.mkdir()
        target = workdir / 'target'
        target.mkdir()
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        helper = write_transfer_helper(workdir, root, receiver, sender, spool)
        register_users(binary, data, members, vault)
        admins = workdir / 'admins'
        admins.write_text('1\n')
        bbs = Server(
            binary,
            data,
            members=members,
            vault=vault,
            zhelper=helper,
            admins=admins,
            menu=True,
            telnet=True,
            language='en',
            options=['--ui-policy', 'MEMBERS', '--ui-allow', 'rtbbs,mmm'],
        )
        terminal = Telnet(bbs.port)
        guest = Telnet(bbs.port)
        api = LineConnector('127.0.0.1', bbs.port, 'alice', PASSWORD)

        def downloaded(ident):
            api.protocol.send(f'FILESTATS {ident}')
            count = None
            while True:
                row = api.protocol.line()
                if row.startswith(b'DOWNLOADCOUNT '):
                    count = int(row.split()[2])
                if row.startswith(b'END NEXT '):
                    break
            return count

        try:
            guest.until()
            assert b'log in' in guest.cmd('ZUPLOAD').lower()
            guest.close()
            terminal.until()
            terminal.cmd('LOGIN bob', b'> ')
            terminal.cmd(PASSWORD)
            assert b'Vault (' in terminal.cmd('VAULT')
            check_file_round_trips(
                terminal, sender, receiver, source, target, api, downloaded, spool
            )
            check_batch_receipts(terminal, receiver, source, workdir, downloaded, failed, spool)
            check_failed_transfers(terminal, receiver, sender, source, target, failed, spool)
            check_talk_during_transfer(terminal, api, bbs)
            check_engine_limit(terminal, bbs, failed)
            check_hidden_download(terminal, api, failed)
            check_board_uploads(terminal, ctl, vault, sender, source, failed, spool)
            check_mmm_transfers(bbs, sender, receiver, source, target, spool, downloaded)
            check_revoked_connection(terminal, api, rights)
        finally:
            terminal.close()
            api.close()
            bbs.close()
        time.sleep(0.1)
        assert not spool_contents(spool), spool_contents(spool)
        if os.getenv('LINER_TEST_ZMODEM_SSH') == '1':
            ssh_personal_check(binary, workdir, data, members, helper, spool, sender, source)
    print(
        'PASS: menu ZMODEM upload/download all bytes and empty files, original names, SHA-256, listing/search, JP/EN, skip/cancel, guest denial, revocation and spool cleanup'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
