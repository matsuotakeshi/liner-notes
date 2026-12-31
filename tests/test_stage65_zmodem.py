"""Stage64: 16 private attachments transferred in one ZMODEM session."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import sys
import tempfile
from member_fixture import login_member
from test_members import PASSWORD
from test_telnet import Client as Telnet
from test_zmodem_menu import transfer
from zmodem_mail_fixture import (
    MailSessions,
    check_batch_download,
    check_revocation,
    check_single_download,
    start_mail_server,
    send_batch,
)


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
    login_member(session, 'bob', PASSWORD)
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
        server, spool, source, target = start_mail_server(binary, workspace, root, receiver, sender)
        clients = MailSessions(server)
        try:
            clients.login()
            extras, names = prepare_attachments(source)
            name = names[0]
            payload = extras[name]
            deliver_batch(clients.bob, sender, source, names, clients.raw)
            assert clients.api.info(1) == (len(payload), hashlib.sha256(payload).hexdigest())
            check_single_download(clients.alice, clients.sysop, receiver, target, name, payload)
            check_batch_download(
                clients.alice, clients.sysop, receiver, workspace, name, payload, extras
            )
            assert not spool_contents(spool)
            small, large = interrupt_upload(clients.bob, sender, source, spool)
            clients.bob = Telnet(server.port)
            check_resume(clients.bob, sender, source, spool, clients.writer, small, large)
            check_revocation(clients.bob, clients.sysop)
        finally:
            clients.close()
            server.close()
    print(
        'PASS stage65: real 16-attachment ZMODEM batch, batch upload/download, SYSOP batch denial, private batch TCP-cut resume, receipt, SHA256, public-vault independence, SYSOP denial and revocation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
