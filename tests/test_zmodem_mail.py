"""Real private mail attachment ZMODEM with the public vault disabled."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import sys
import tempfile
from chat_fixture import command
from zmodem_mail_fixture import (
    MailSessions,
    check_revocation,
    check_single_download,
    start_mail_server,
    upload_attachment,
)


def send_attachment(raw, api, payload):
    command(raw, 'MAIL SEND alice attached', b'MAIL EDIT ')
    command(raw, '/ATTACH 1', b'MAIL ATTACHMENT 1')
    raw.send(b'private body\n')
    command(raw, '.', b'MAIL SENT 1')
    assert api.info(1) == (len(payload), hashlib.sha256(payload).hexdigest())


def run(binary, ctl, receiver, sender):
    binary, receiver, sender = [
        str(pathlib.Path(executable).resolve()) for executable in (binary, receiver, sender)
    ]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='mail-zmodem-') as d:
        directory = pathlib.Path(d)
        server, spool, source, target = start_mail_server(binary, directory, root, receiver, sender)
        clients = MailSessions(server)
        try:
            clients.login()
            payload, name = upload_attachment(clients.bob, sender, source)
            send_attachment(clients.raw, clients.api, payload)
            check_single_download(clients.alice, clients.sysop, receiver, target, name, payload)
            assert not spool_contents(spool)
            check_revocation(clients.bob, clients.sysop)
        finally:
            clients.close()
            server.close()
    print(
        'PASS: real ZMODEM mail attachment upload/download, receipt, SHA256, public-vault independence, SYSOP denial and revocation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
