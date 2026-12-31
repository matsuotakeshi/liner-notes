"""Real private mail attachment ZMODEM with the public vault disabled."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import sys
import tempfile
from test_members import PASSWORD
from zmodem_fixture import MailCommands
from test_telnet import Client as Telnet
from chat_fixture import command
from transfer_connectors import MailConnector
from zmodem_mail_fixture import (
    check_revocation,
    check_single_download,
    login_members,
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
        bob = Telnet(server.port)
        alice = Telnet(server.port)
        sysop = Telnet(server.port)
        writer = MailConnector('127.0.0.1', server.port, 'bob', PASSWORD)
        raw = MailCommands(writer)
        api = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        try:
            login_members(bob, alice, sysop)
            payload, name = upload_attachment(bob, sender, source)
            send_attachment(raw, api, payload)
            check_single_download(alice, sysop, receiver, target, name, payload)
            assert not spool_contents(spool)
            check_revocation(bob, sysop)
        finally:
            bob.close()
            alice.close()
            sysop.close()
            raw.close()
            api.close()
            server.close()
    print(
        'PASS: real ZMODEM mail attachment upload/download, receipt, SHA256, public-vault independence, SYSOP denial and revocation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
