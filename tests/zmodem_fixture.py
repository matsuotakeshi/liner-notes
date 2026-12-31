"""Shared ZMODEM test clients, registration and download accounting."""

from contextlib import closing
import select
import subprocess
import time

from connection_fixture import connected_clients
from member_fixture import register_in_order
from test_board import Server
from test_members import auth
from test_runtime import Client


def start_upload_sender(right, sender, source, names):
    """The caller owns both the socket and the returned process."""
    return subprocess.Popen(
        [sender, '--binary', '--quiet', '--escape', '--syslog=off', '--'] + names,
        cwd=source,
        stdin=right,
        stdout=right,
        stderr=subprocess.DEVNULL,
    )


def relay_until_cut(c, left, pending, cut, deadline, *, poll_interval):
    """Count sender bytes before Telnet escaping and retain pending responses."""
    sent = 0
    while sent < cut:
        assert time.monotonic() < deadline
        reads, writes, _ = select.select(
            [left, c.sock], [left] if pending else [], [], poll_interval
        )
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


def prepare_transfer_dirs(directory, *, private_spool=False, source_name='source'):
    spool = directory / 'spool'
    if private_spool:
        spool.mkdir(mode=0o700)
    else:
        spool.mkdir()
    source = directory / source_name
    source.mkdir()
    target = directory / 'target'
    target.mkdir()
    return spool, source, target


class MailCommands:
    def __init__(self, connector):
        self.connector = connector

    def send(self, data):
        self.connector.protocol.wire.send_bytes(data)

    def line(self):
        return self.connector.protocol.line()

    def close(self):
        self.connector.close()


def read_download_count(api, *, end_prefix):
    """Consume the whole FILESTATS response using the caller's original terminator."""
    count = None
    while True:
        row = api.protocol.line()
        if row.startswith(b'DOWNLOADCOUNT '):
            count = int(row.split()[2])
        if row.startswith(end_prefix):
            return count


def register_mail_users(binary, data, members):
    names = ('alice', 'bob', 'carol')
    with closing(Server(binary, data, members=members)) as server:
        with connected_clients(Client, server.port, len(names)) as clients:
            for member_client, login in zip(clients, names):
                auth(member_client, login, True)


def register_uploader(binary, notes, users):
    with closing(Server(binary, notes, members=users)) as server:
        register_in_order(server, ('alice',))


class UploadStation:
    """Isolated files and English Telnet server for interrupted upload scenarios."""

    def __init__(self, directory):
        self.spool = directory / 'spool'
        self.source = directory / 'source'
        self.spool.mkdir()
        self.source.mkdir()
        self.vault = directory / 'vault'
        self.notes = directory / 'notes'
        self.users = directory / 'users'

    def start(self, binary, helper, *, display_dir=None):
        register_uploader(binary, self.notes, self.users)
        display = {} if display_dir is None else {'options': ['--display-dir', str(display_dir)]}
        return Server(
            binary,
            self.notes,
            members=self.users,
            vault=self.vault,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
            **display,
        )
