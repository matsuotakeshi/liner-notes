"""Real terminal batch upload and interrupted upload/download wire resumption."""

from test_zmodem_workflows import spool_contents
import errno
import hashlib
import pathlib
import select
import shlex
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_zmodem_menu import transfer
from transfer_connectors import LineConnector
from posix_locks import file_lock


def interrupt(c, sender, source, name, *, spool, cut=1400000):
    left, right = socket.socketpair()
    proc = subprocess.Popen(
        [sender, '--binary', '--quiet', '--escape', '--syslog=off', '--']
        + ([name] if isinstance(name, str) else name),
        cwd=source,
        stdin=right,
        stdout=right,
        stderr=subprocess.DEVNULL,
    )
    right.close()
    pending = bytearray(c.buf)
    c.buf = b''
    sent = 0
    deadline = time.monotonic() + 20
    left.setblocking(False)
    try:
        while sent < cut:
            assert time.monotonic() < deadline
            reads, writes, _ = select.select([left, c.sock], [left] if pending else [], [], 0.01)
            if left in writes:
                try:
                    n = left.send(pending)
                    del pending[:n]
                except BlockingIOError:
                    pass
            if left in reads:
                data = left.recv(min(8192, cut - sent))
                assert data
                c.send(data.replace(b'\xff', b'\xff\xff'))
                sent += len(data)
            if c.sock in reads:
                c.receive()
                pending.extend(c.buf)
                c.buf = b''
        # The client byte count includes bytes still buffered by TCP or the relay.
        # Wait for the interrupted file itself to reach the receiver's staging area.
        staged_name = name if isinstance(name, str) else name[-1]
        while True:
            partials = list(spool.glob('pending-*/data/' + staged_name))
            try:
                if len(partials) == 1 and partials[0].stat().st_size > 1024:
                    break
            except FileNotFoundError:
                pass
            remaining = deadline - time.monotonic()
            assert remaining > 0, f'receiver did not stage {staged_name} before disconnect'
            time.sleep(min(0.05, remaining))
        work = partials[0].parents[1]
        assert len(list(work.glob('liner-zmodem-log-*'))) == 1, (
            'receiver journal not scoped to pending transfer'
        )
        c.close()  # Actual TCP interruption while the runtime helper owns the wire.
    finally:
        left.close()
        proc.terminate()
        proc.wait(timeout=5)


def wait_for_partials(spool, names, timeout=30):
    # The receiver may still be draining buffered data after the TCP interruption.
    # Keep exact file expectations and wait for its existing lease to be released.
    deadline = time.monotonic() + timeout
    expected = sorted(names)
    state = 'not ready'
    while True:
        files = sorted(spool.glob('pending-*/data/*'))
        sizes = []
        try:
            sizes = [(str(p.relative_to(spool)), p.stat().st_size) for p in files]
            if sorted(p.name for p in files) == expected and len({p.parent for p in files}) == 1:
                with file_lock(files[0].parents[1] / 'lock', create=False):
                    current = sorted(spool.glob('pending-*/data/*'))
                    if current == files:
                        return files
                    state = 'file set changed'
            else:
                state = 'file set mismatch'
        except OSError as error:
            if error.errno not in (errno.EACCES, errno.EAGAIN, errno.ENOENT):
                raise
            state = 'lock/file unavailable: errno ' + str(error.errno)
        remaining = deadline - time.monotonic()
        assert remaining > 0, (
            f'interrupted upload cleanup timed out after {timeout}s: expected={expected}, observed={sizes}, state={state}'
        )
        time.sleep(min(0.1, remaining))


def assert_empty(spool):
    entries = spool_contents(spool)
    # Report categories only. Do not print filenames or transfer metadata.
    assert not entries, [
        next(
            (
                kind
                for kind in ('pending-', 'retained-', 'liner-zmodem-log-')
                if path.name.startswith(kind)
            ),
            'other',
        )
        for path in entries
    ]


def prepare_helper(work_dir, root, receiver, sender, spool):
    helper = work_dir / 'helper'
    helper.write_text(
        '#!/bin/sh\nexec '
        + shlex.join(
            [
                sys.executable,
                str(root / 'scripts/zmodem_host.py'),
                '--receiver',
                receiver,
                '--sender',
                sender,
                '--spool-root',
                str(spool),
                '--timeout',
                '8',
            ]
        )
        + ' -- "$@"\n'
    )
    helper.chmod(0o700)
    return helper


def register_alice(binary, data, users, vault):
    server = Server(binary, data, members=users, vault=vault)
    member = Client(server.port)
    try:
        auth(member, 'alice', True)
    finally:
        member.close()
        server.close()


def set_vault_policies(ctl, vault):
    # Root policy and inherited board read/registration rights.
    for args in (['-', 'all', 'member'], ['open', 'member', 'member'], ['private', 'l3', 'l3']):
        subprocess.run([ctl, 'board-set', str(vault)] + args, check=True, capture_output=True)


def login_on_terminal(terminal):
    terminal.until()
    terminal.cmd('LOGIN alice', b'> ')
    terminal.cmd(PASSWORD)


def check_initial_batch(terminal, sender, source, api, spool):
    payloads = {
        'one.bin': b'one' + bytes(range(256)) * 256,
        'two.bin': b'two' + bytes(range(256)) * 128,
    }
    for name, body in payloads.items():
        (source / name).write_bytes(body)
    terminal.cmd('ZUPLOADBATCH open|batch description', b'16 GiB total.\r\n')
    code, out, err = transfer(terminal, sender, ['--'] + list(payloads), source)
    assert code == 0 and b'Uploaded 2 files' in out, (code, out, err)
    for ident, body in enumerate(payloads.values(), 1):
        assert api.info(ident) == (len(body), hashlib.sha256(body).hexdigest())
    assert_empty(spool)
    api.protocol.send('FILE 1')
    rows = []
    while True:
        row = api.protocol.line()
        rows.append(row)
        if row == b'END FILE':
            break
    assert any(b'open' in row for row in rows) and any(
        b'batch description' in row for row in rows
    ), rows
    return payloads


def check_denied_batch(terminal, spool):
    # This check fails before receiving or reserving a private-board file.
    terminal.cmd('ZUPLOADBATCH private|denied', b'16 GiB total.\r\n')
    assert b'failed or cancelled' in terminal.until()
    assert_empty(spool)


def interrupt_upload(terminal, sender, source, spool):
    payload = bytes(range(256)) * 8192
    name = 'resume.bin'
    (source / name).write_bytes(payload)
    terminal.cmd('ZUPLOADIN open|resume description', b'1 GiB.\r\n')
    interrupt(terminal, sender, source, name, spool=spool)
    pending = wait_for_partials(spool, [name])
    assert len(pending) == 1 and 1024 < pending[0].stat().st_size < len(payload)
    retained = pending[0].stat().st_size
    return payload, name, retained


def check_resumed_upload(terminal, sender, name, source, api, payload, retained, spool):
    terminal.cmd('ZRESUME open|resume description', b'1 GiB.\r\n')
    sent = [0]
    original_send = terminal.send

    def counted(data):
        sent[0] += len(data)
        return original_send(data)

    terminal.send = counted
    code, out, err = transfer(terminal, sender, ['--', name], source)
    terminal.send = original_send
    assert code == 0 and b'published' in out, (code, out, err)
    assert api.info(3) == (len(payload), hashlib.sha256(payload).hexdigest())
    assert sent[0] < len(payload), (retained, sent[0], len(payload))
    assert_empty(spool)
    return sent


def interrupt_batch(terminal, sender, source, name, spool):
    # Batch retry includes the completed first file and interrupted second file.
    terminal.cmd('ZUPLOADBATCH open|resume batch', b'16 GiB total.\r\n')
    interrupt(terminal, sender, source, ['one.bin', name], spool=spool)
    assert len(wait_for_partials(spool, ['one.bin', name])) == 2


def check_resumed_batch(terminal, sender, name, source, api, payloads, payload, spool):
    terminal.cmd('ZUPLOADBATCHRESUME open|resume batch', b'16 GiB total.\r\n')
    code, out, err = transfer(terminal, sender, ['--', 'one.bin', name], source)
    assert code == 0 and b'Uploaded 2 files' in out, (code, out, err)
    assert api.info(4) == (
        len(payloads['one.bin']),
        hashlib.sha256(payloads['one.bin']).hexdigest(),
    )
    assert api.info(5) == (len(payload), hashlib.sha256(payload).hexdigest())
    assert_empty(spool)


def check_resumed_download(terminal, target, name, payload, receiver):
    # Receiver preserves its own partial and requests resumption from the sender.
    (target / name).write_bytes(payload[:1048576])
    terminal.cmd('ZDOWNLOAD 3', b'1 GiB.\r\n')
    code, out, err = transfer(terminal, receiver, ['--resume', '--resume'], target)
    assert code == 0 and b'sent (' in out and (target / name).read_bytes() == payload, (
        code,
        out,
        err,
    )


def check_staging_paths(work_dir, receiver, sender, source):
    # Even in resume mode, peer-provided parent paths must not escape staging.
    from test_zmodem import peer
    from test_zmodem_workflows import fails
    from zmodem_connector import ZmodemProcess

    stage = work_dir / 'path-check'
    stage.mkdir()
    (stage / 'safe.bin').write_bytes(b'partial')
    outside = work_dir / 'outside.bin'
    outside.write_bytes(b'outside unchanged')
    engine = ZmodemProcess(receiver, sender, 5)
    fails(
        lambda: peer(
            sender,
            ['--full-path', '--', '../outside.bin'],
            source,
            lambda fd: engine.receive_resume(stage, fd, fd, lambda: None),
        )
    )
    assert (
        outside.read_bytes() == b'outside unchanged'
        and (stage / 'safe.bin').read_bytes() == b'partial'
    )
    # Different retained bytes restart from zero instead of mixing contents.
    replacement = bytes(range(256)) * 64
    (source / 'safe.bin').write_bytes(replacement)
    peer(
        sender,
        ['--', 'safe.bin'],
        source,
        lambda fd: engine.receive_resume(stage, fd, fd, lambda: None),
    )
    assert (stage / 'safe.bin').read_bytes() == replacement


def interrupt_mail_upload(terminal, sender, source, spool):
    # Private mail uses its own identity/storage namespace on the same account.
    private = bytes(range(256)) * 512
    (source / 'private.bin').write_bytes(private)
    terminal.cmd('ZMAILUPLOAD private resume', b'1 GiB.\r\n')
    interrupt(terminal, sender, source, 'private.bin', cut=90000, spool=spool)
    (private_partial,) = wait_for_partials(spool, ['private.bin'])
    retained_private = private_partial.stat().st_size
    assert 1024 < retained_private < len(private), retained_private
    return private, retained_private


def check_resumed_mail(terminal, sender, source, server, private, spool):
    terminal.cmd('ZMAILRESUME private resume', b'1 GiB.\r\n')
    code, out, err = transfer(terminal, sender, ['--', 'private.bin'], source)
    assert code == 0 and b'Private mail file #1 ready' in out, (code, out, err)
    from transfer_connectors import MailConnector

    private_api = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        assert private_api.info(1) == (len(private), hashlib.sha256(private).hexdigest())
    finally:
        private_api.close()
    assert_empty(spool)


def run(binary, ctl, receiver, sender):
    binary, ctl, receiver, sender = [
        str(pathlib.Path(x).resolve()) for x in (binary, ctl, receiver, sender)
    ]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='z56-') as directory:
        work_dir = pathlib.Path(directory)
        vault = work_dir / 'vault'
        data = work_dir / 'bbs'
        users = work_dir / 'users'
        spool = work_dir / 'spool'
        spool.mkdir()
        source = work_dir / 'source'
        source.mkdir()
        target = work_dir / 'target'
        target.mkdir()
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        helper = prepare_helper(work_dir, root, receiver, sender, spool)
        register_alice(binary, data, users, vault)
        set_vault_policies(ctl, vault)
        server = Server(
            binary,
            data,
            members=users,
            vault=vault,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
        )
        terminal = Telnet(server.port)
        api = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        try:
            login_on_terminal(terminal)
            payloads = check_initial_batch(terminal, sender, source, api, spool)
            check_denied_batch(terminal, spool)
            payload, name, retained = interrupt_upload(terminal, sender, source, spool)

            terminal = Telnet(server.port)
            login_on_terminal(terminal)
            sent = check_resumed_upload(
                terminal, sender, name, source, api, payload, retained, spool
            )
            interrupt_batch(terminal, sender, source, name, spool)

            terminal = Telnet(server.port)
            login_on_terminal(terminal)
            check_resumed_batch(terminal, sender, name, source, api, payloads, payload, spool)
            check_resumed_download(terminal, target, name, payload, receiver)
            check_staging_paths(work_dir, receiver, sender, source)
            private, retained_private = interrupt_mail_upload(terminal, sender, source, spool)

            terminal = Telnet(server.port)
            login_on_terminal(terminal)
            check_resumed_mail(terminal, sender, source, server, private, spool)
            print(
                f'PASS: real Telnet batch upload/board ACL/description; TCP cut retained {retained} bytes; resumed upload wire {sent[0]} < full payload {len(payload)}; SHA-256 matches; batch/download/private-mail resume ({retained_private} private bytes retained), path rejection and changed-prefix restart'
            )
        finally:
            terminal.close()
            api.close()
            server.close()


if __name__ == '__main__':
    run(*sys.argv[1:])
