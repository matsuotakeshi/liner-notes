"""Private mail over Telnet with ZMODEM and a separate SYSOP connection."""

from chat_fixture import command
from test_board import Server
from test_members import PASSWORD
from test_zmodem_menu import transfer
from zmodem_host_fixture import write_transfer_helper
from test_telnet import Client as Telnet
from transfer_connectors import MailConnector
from zmodem_fixture import MailCommands, register_mail_users


def start_mail_server(binary, directory, root, receiver, sender):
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
    return server, spool, source, target


class MailSessions:
    """Two members and a SYSOP on Telnet, plus separate attachment connections."""

    def __init__(self, server):
        self.bob = Telnet(server.port)
        self.alice = Telnet(server.port)
        self.sysop = Telnet(server.port)
        self.writer = MailConnector('127.0.0.1', server.port, 'bob', PASSWORD)
        self.raw = MailCommands(self.writer)
        self.api = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)

    def login(self):
        for session, login in [(self.bob, 'bob'), (self.alice, 'alice'), (self.sysop, 'carol')]:
            session.until()
            session.cmd('LOGIN ' + login, b'> ')
            session.cmd(PASSWORD)
            session.cmd('PAGER OFF')

    def close(self):
        self.bob.close()
        self.alice.close()
        self.sysop.close()
        self.raw.close()
        self.api.close()


def upload_attachment(bob, sender, source):
    payload = bytes(range(256)) * 81
    name = 'mail-private.bin'
    (source / name).write_bytes(payload)
    bob.cmd('ZMAILUPLOAD private', b'1 GiB.\r\n')
    code, out, err = transfer(bob, sender, ['--', name], source)
    assert code == 0 and b'Private mail file #1 ready' in out, (code, out, err)
    return payload, name


def send_batch(raw):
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
