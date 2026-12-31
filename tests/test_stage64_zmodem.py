"""Stage64: 16 private attachments transferred in one ZMODEM session."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import sys
import tempfile
from test_members import PASSWORD
from zmodem_fixture import MailCommands
from test_telnet import Client as Telnet
from transfer_connectors import MailConnector
from zmodem_mail_fixture import (
    check_batch_download,
    check_revocation,
    check_single_download,
    login_members,
    start_mail_server,
    send_batch,
    upload_attachment,
)


def _send_duplicate_names(writer, name, raw):
    extras = {}
    for ident in range(2, 17):
        content = ('private-attachment-' + str(ident)).encode()
        new = writer.begin(len(content), hashlib.sha256(content).hexdigest(), name, 'batch')
        assert new == ident
        writer.write(new, 0, content)
        writer.finish(new)
        extras[str(ident) + '-' + name] = content
    send_batch(raw)
    return extras


def run(binary, ctl, receiver, sender):
    binary, receiver, sender = [str(pathlib.Path(x).resolve()) for x in (binary, receiver, sender)]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='mail-zmodem-') as d:
        p = pathlib.Path(d)
        s, spool, source, target = start_mail_server(binary, p, root, receiver, sender)
        c = Telnet(s.port)
        a = Telnet(s.port)
        sysop = Telnet(s.port)
        writer = MailConnector('127.0.0.1', s.port, 'bob', PASSWORD)
        raw = MailCommands(writer)
        api = MailConnector('127.0.0.1', s.port, 'alice', PASSWORD)
        try:
            login_members(c, a, sysop)
            payload, name = upload_attachment(c, sender, source)
            extras = _send_duplicate_names(writer, name, raw)
            assert api.info(1) == (len(payload), hashlib.sha256(payload).hexdigest())
            check_single_download(a, sysop, receiver, target, name, payload)
            check_batch_download(a, sysop, receiver, p, name, payload, extras)
            assert not spool_contents(spool)
            check_revocation(c, sysop)
        finally:
            c.close()
            a.close()
            sysop.close()
            raw.close()
            api.close()
            s.close()
    print(
        'PASS stage64: real 16-attachment ZMODEM batch, duplicate filenames, SYSOP batch denial, single-file upload/download, receipt, SHA256, public-vault independence, SYSOP denial and revocation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
