"""Stage64: 16 private attachments transferred in one ZMODEM session."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import shlex
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_talk import command
from test_zmodem_menu import transfer
from transfer_connectors import MailConnector


class MailCommands:
    def __init__(self, connector):
        self.connector = connector

    def send(self, data):
        self.connector.protocol.wire.send_bytes(data)

    def line(self):
        return self.connector.protocol.line()

    def close(self):
        self.connector.close()


def write_helper(workspace, root, receiver, sender, spool):
    helper = workspace / 'helper'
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
                '5',
            ]
        )
        + ' -- "$@"\n'
    )
    helper.chmod(0o700)
    return helper


def register_members(binary, data, members, workspace):
    server = Server(binary, data, members=members)
    clients = [Client(server.port) for _ in range(3)]
    try:
        for session, login in zip(clients, ('alice', 'bob', 'carol')):
            auth(session, login, True)
    finally:
        for session in clients:
            session.close()
        server.close()
    admins = workspace / 'admins'
    admins.write_text('3\n')
    return admins


def login_members(session, recipient, sysop):
    for terminal, login in [(session, 'bob'), (recipient, 'alice'), (sysop, 'carol')]:
        terminal.until()
        terminal.cmd('LOGIN ' + login, b'> ')
        terminal.cmd(PASSWORD)
        terminal.cmd('PAGER OFF')


def prepare_attachments(source):
    extras = {}
    names = []
    for ident in range(1, 17):
        name = f'attachment-{ident:02d}.bin'
        content = bytes(range(256)) * (ident + 1)
        (source / name).write_bytes(content)
        extras[name] = content
        names.append(name)
    return extras, names


def deliver_batch(session, sender, source, names, raw):
    session.cmd('ZMAILUPLOADBATCH private-batch', b'16 GiB total.\r\n')
    code, out, err = transfer(session, sender, ['--'] + names, source)
    assert code == 0 and b'Private mail batch ready: 16 files' in out, (code, out, err)
    command(raw, 'MAIL SEND alice attached', b'MAIL EDIT ')
    for ident in range(1, 17):
        command(raw, '/ATTACH ' + str(ident), ('MAIL ATTACHMENT ' + str(ident)).encode())
    raw.send(b'private body\n')
    command(raw, '.', b'MAIL SENT 1')


def check_single_download(recipient, sysop, receiver, target, name, payload):
    recipient.cmd('ZMAILDOWNLOAD 1', b'1 GiB.\r\n')
    code, out, err = transfer(recipient, receiver, ['--restricted', '--protect'], target)
    assert code == 0 and b'sent (' in out, (code, out, err)
    assert (target / name).read_bytes() == payload
    sysop.cmd('ZMAILDOWNLOAD 1', b'1 GiB.\r\n')
    assert b'failed or cancelled' in sysop.until()


def check_batch_download(recipient, sysop, receiver, workspace, name, payload, extras):
    batch = workspace / 'batch'
    batch.mkdir()
    recipient.cmd('ZMAILDOWNLOADALL 1', b'16 GiB total.\r\n')
    code, out, err = transfer(recipient, receiver, ['--restricted', '--protect'], batch)
    assert code == 0 and b'Batch sent: 16 files' in out, (code, out, err)
    assert (batch / name).read_bytes() == payload
    for filename, content in extras.items():
        assert (batch / filename).read_bytes() == content
    assert len(list(batch.iterdir())) == 16
    assert b'unavailable' in sysop.cmd('ZMAILDOWNLOADALL 1')


def interrupt_upload(session, sender, source, spool):
    # Actual TCP cut inside a private two-file upload, then resume its bytes.
    from test_zmodem_batch_resume import interrupt
    import time

    small = b'private-first' * 1000
    large = bytes(range(256)) * 8192
    (source / 'resume-a.bin').write_bytes(small)
    (source / 'resume-b.bin').write_bytes(large)
    session.cmd('ZMAILUPLOADBATCH private-resume', b'16 GiB total.\r\n')
    interrupt(session, sender, source, ['resume-a.bin', 'resume-b.bin'], spool=spool)
    time.sleep(1.5)
    retained = list(spool.glob('pending-*/data/resume-b.bin'))
    assert len(retained) == 1 and 1024 < retained[0].stat().st_size < len(large)
    return small, large


def check_resume(session, sender, source, spool, writer, small, large):
    session.until()
    session.cmd('LOGIN bob', b'> ')
    session.cmd(PASSWORD)
    session.cmd('ZMAILRESUMEBATCH private-resume', b'16 GiB total.\r\n')
    sent = [0]
    original = session.send

    def counted(data):
        sent[0] += len(data)
        return original(data)

    session.send = counted
    code, out, err = transfer(session, sender, ['--', 'resume-a.bin', 'resume-b.bin'], source)
    session.send = original
    assert code == 0 and b'Private mail batch ready: 2 files' in out, (code, out, err)
    assert sent[0] < len(large), (sent[0], len(large))
    assert writer.info(17) == (len(small), hashlib.sha256(small).hexdigest())
    assert writer.info(18) == (len(large), hashlib.sha256(large).hexdigest())
    assert not spool_contents(spool)


def check_revocation(session, sysop):
    # A board/member epoch change interrupts a private transfer too.
    session.cmd('ZMAILUPLOAD', b'1 GiB.\r\n')
    sysop.cmd('LEVEL 2 1')
    import time

    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if not session.sock.recv(4096):
            break
    else:
        raise AssertionError('private transfer remained active after revocation')


def run(binary, ctl, receiver, sender):
    binary, receiver, sender = [
        str(pathlib.Path(terminal).resolve()) for terminal in (binary, receiver, sender)
    ]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='mail-zmodem-') as directory:
        workspace = pathlib.Path(directory)
        data = workspace / 'bbs'
        members = workspace / 'members'
        spool = workspace / 'spool'
        source = workspace / 'source'
        target = workspace / 'target'
        for path in (spool, source, target):
            path.mkdir()
        helper = write_helper(workspace, root, receiver, sender, spool)
        admins = register_members(binary, data, members, workspace)
        server = Server(
            binary,
            data,
            members=members,
            admins=admins,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
            options=['--disable', 'vault'],
        )
        session = Telnet(server.port)
        recipient = Telnet(server.port)
        sysop = Telnet(server.port)
        writer = MailConnector('127.0.0.1', server.port, 'bob', PASSWORD)
        raw = MailCommands(writer)
        api = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        try:
            login_members(session, recipient, sysop)
            extras, names = prepare_attachments(source)
            name = names[0]
            payload = extras[name]
            deliver_batch(session, sender, source, names, raw)
            assert api.info(1) == (len(payload), hashlib.sha256(payload).hexdigest())
            check_single_download(recipient, sysop, receiver, target, name, payload)
            check_batch_download(recipient, sysop, receiver, workspace, name, payload, extras)
            assert not spool_contents(spool)
            small, large = interrupt_upload(session, sender, source, spool)
            session = Telnet(server.port)
            check_resume(session, sender, source, spool, writer, small, large)
            check_revocation(session, sysop)
        finally:
            session.close()
            recipient.close()
            sysop.close()
            raw.close()
            api.close()
            server.close()
    print(
        'PASS stage65: real 16-attachment ZMODEM batch, batch upload/download, SYSOP batch denial, private batch TCP-cut resume, receipt, SHA256, public-vault independence, SYSOP denial and revocation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
