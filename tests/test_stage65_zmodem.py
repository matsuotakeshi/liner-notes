"""Stage64: 16 private attachments transferred in one ZMODEM session."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import sys
import tempfile
from test_board import Server
from test_members import PASSWORD
from zmodem_fixture import MailCommands, register_mail_users
from test_telnet import Client as Telnet
from test_zmodem_menu import transfer, write_transfer_helper
from transfer_connectors import MailConnector
from zmodem_mail_fixture import (
    check_batch_download,
    check_revocation,
    check_single_download,
    login_members,
    send_batch,
)


def register_members(binary, data, members, workspace):
    register_mail_users(binary, data, members)
    admins = workspace / 'admins'
    admins.write_text('3\n')
    return admins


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
    send_batch(raw)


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
        helper = write_transfer_helper(workspace, root, receiver, sender, spool, timeout=5)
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
