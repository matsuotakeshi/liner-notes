"""Real private mail attachment ZMODEM with the public vault disabled."""

from test_zmodem_workflows import spool_contents
import hashlib
import pathlib
import sys
import tempfile
from test_board import Server
from test_members import PASSWORD
from zmodem_fixture import MailCommands, register_mail_users
from test_telnet import Client as Telnet
from chat_fixture import command
from test_zmodem_menu import transfer, write_transfer_helper
from transfer_connectors import MailConnector


def login_members(bob, alice, sysop):
    for session, login in [(bob, 'bob'), (alice, 'alice'), (sysop, 'carol')]:
        session.until()
        session.cmd('LOGIN ' + login, b'> ')
        session.cmd(PASSWORD)
        session.cmd('PAGER OFF')


def upload_attachment(bob, sender, source):
    payload = bytes(range(256)) * 81
    name = 'mail-private.bin'
    (source / name).write_bytes(payload)
    bob.cmd('ZMAILUPLOAD private', b'1 GiB.\r\n')
    code, out, err = transfer(bob, sender, ['--', name], source)
    assert code == 0 and b'Private mail file #1 ready' in out, (code, out, err)
    return payload, name


def send_attachment(raw, api, payload):
    command(raw, 'MAIL SEND alice attached', b'MAIL EDIT ')
    command(raw, '/ATTACH 1', b'MAIL ATTACHMENT 1')
    raw.send(b'private body\n')
    command(raw, '.', b'MAIL SENT 1')
    assert api.info(1) == (len(payload), hashlib.sha256(payload).hexdigest())


def check_download(alice, receiver, target, name, payload):
    alice.cmd('ZMAILDOWNLOAD 1', b'1 GiB.\r\n')
    code, out, err = transfer(alice, receiver, ['--restricted', '--protect'], target)
    assert code == 0 and b'sent (' in out, (code, out, err)
    assert (target / name).read_bytes() == payload


def check_sysop_denial(sysop, spool):
    sysop.cmd('ZMAILDOWNLOAD 1', b'1 GiB.\r\n')
    assert b'failed or cancelled' in sysop.until()
    assert not spool_contents(spool)


def check_revocation(bob, sysop):
    # A board/member epoch change interrupts a private transfer too.
    bob.cmd('ZMAILUPLOAD', b'1 GiB.\r\n')
    sysop.cmd('LEVEL 2 1')
    import time

    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if not bob.sock.recv(4096):
            break
    else:
        raise AssertionError('private transfer remained active after revocation')


def run(binary, ctl, receiver, sender):
    binary, receiver, sender = [
        str(pathlib.Path(executable).resolve()) for executable in (binary, receiver, sender)
    ]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='mail-zmodem-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        members = directory / 'members'
        spool = directory / 'spool'
        source = directory / 'source'
        target = directory / 'target'
        for path in (spool, source, target):
            path.mkdir()
        helper = write_transfer_helper(directory, root, receiver, sender, spool, timeout=5)
        register_mail_users(binary, data, members)
        admins = directory / 'admins'
        admins.write_text('3\n')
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
            check_download(alice, receiver, target, name, payload)
            check_sysop_denial(sysop, spool)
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
