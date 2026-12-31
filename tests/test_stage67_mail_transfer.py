"""Actual selected-protocol mail payloads, with public vault disabled."""

from contextlib import ExitStack, closing, contextmanager
import pathlib
import sys
import tempfile
import hashlib
from member_fixture import login_member, register_station_members
from test_board import Server
from test_telnet import Client as Telnet
from test_members import PASSWORD
from transfer_peer_fixture import send_xy, receive_xy, transfer_legacy
from zmodem_host_fixture import write_transfer_helper

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from transfer_connectors import MailConnector, RemoteError
from zmodem_fixture import MailCommands
from chat_fixture import command


def _write_mail_payload(source, ident, code):
    name = f'mail{ident}.bin'
    payload = b'Mail text\r\nsecond line\r\n' if code == 't' else bytes(range(256)) * 9 + b'end'
    (source / name).write_bytes(payload)
    return name, payload


def _upload_attachment(c, source, sender, mode, code, name, payload):
    description = (
        f'{name}|{len(payload) if code == "x" else 0}|mail' if code in ('x', 't') else 'mail'
    )
    c.cmd('MAILUPLOAD ' + description, b'selected protocol.\r\n')
    if code in ('x', 'y'):
        status, out, err = send_xy(c, sender, source, name, xmodem=code == 'x')
    else:
        status, out, err = transfer_legacy(c, ROOT, code, 'send', name, source)
    assert status == 0 and b'transfer completed' in out, (mode, status, out, err)


def _send_private_attachment(api, raw, other, ident, payload):
    assert api.info(ident) == (len(payload), hashlib.sha256(payload).hexdigest())
    command(raw, 'MAIL SEND bob transfer', b'MAIL EDIT ')
    command(raw, f'/ATTACH {ident}', b'MAIL ATTACHMENT ')
    raw.send(b'body\n')
    command(raw, '.', b'MAIL SENT ')
    try:
        other.info(ident)
    except RemoteError:
        pass
    else:
        raise AssertionError('SYSOP read private attachment')


def _check_attachment_download(a, receiver, target, mode, code, name, payload):
    if code in ('x', 'y'):
        status, out, err = receive_xy(a, receiver, target, name, xmodem=code == 'x')
    else:
        status, out, err = transfer_legacy(a, ROOT, code, 'receive', name, target)
    assert status == 0, (mode, status, out, err)
    assert (target / name).read_bytes()[: len(payload)] == payload


def _private_mail_server(binary, p, helper):
    register_station_members(binary, p / 'notes', p / 'members', ('alice', 'bob', 'admin'))
    admins = p / 'admins'
    admins.write_text('3\n')
    return Server(
        binary,
        p / 'notes',
        members=p / 'members',
        admins=admins,
        zhelper=helper,
        menu=True,
        telnet=True,
        language='en',
        options=['--disable', 'vault', '--database', str(p / 'liner.sqlite')],
    )



@contextmanager
def _attachment_clients(port):
    clients = []

    def track(client):
        clients.append(client)
        return client

    try:
        sender = track(Telnet(port))
        recipient = track(Telnet(port))
        api = track(MailConnector('127.0.0.1', port, 'alice', PASSWORD))
        raw = MailCommands(api)
        admin = track(MailConnector('127.0.0.1', port, 'admin', PASSWORD))
        for client, name in ((sender, 'alice'), (recipient, 'bob')):
            login_member(client, name, PASSWORD)
            client.cmd('PAGER OFF')
        yield sender, recipient, api, raw, admin
    finally:
        # Close the terminals before the connectors, also on partial setup.
        with ExitStack() as pending:
            for client in reversed(clients):
                pending.callback(client.close)


def run(binary, receiver, sender):
    binary, receiver, sender = map(
        lambda x: str(pathlib.Path(x).resolve()), (binary, receiver, sender)
    )
    with tempfile.TemporaryDirectory(prefix='mail67-') as tmp:
        p = pathlib.Path(tmp)
        spool = p / 'spool'
        spool.mkdir()
        source = p / 'source'
        source.mkdir()
        helper = write_transfer_helper(p, ROOT, receiver, sender, spool, timeout=15)
        with (
            closing(_private_mail_server(binary, p, helper)) as server,
            _attachment_clients(server.port) as (alice, bob, api, raw, admin),
        ):
            for ident, (mode, code) in enumerate(
                (
                    ('XMODEM', 'x'),
                    ('YMODEM', 'y'),
                    ('YMODEM-G', 'g'),
                    ('MLINK', 'm'),
                    ('TEXT', 't'),
                ),
                1,
            ):
                name, payload = _write_mail_payload(source, ident, code)
                alice.cmd('PROTOCOL ' + mode)
                bob.cmd('PROTOCOL ' + mode)
                _upload_attachment(alice, source, sender, mode, code, name, payload)
                _send_private_attachment(api, raw, admin, ident, payload)
                target = p / f'target{ident}'
                target.mkdir()
                bob.cmd(f'MAILDOWNLOAD {ident}', b'selected protocol.\r\n')
                _check_attachment_download(bob, receiver, target, mode, code, name, payload)
            assert b'one file' in alice.cmd('MAILUPLOADBATCH description')
            assert b'PONG' in alice.cmd('PING')
    print('PASS stage67 SQLite private mail X/Y/Y-g/M-LINK/TEXT payloads and SYSOP denial')


if __name__ == '__main__':
    run(*sys.argv[1:])
