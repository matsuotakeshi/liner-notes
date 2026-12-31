"""Actual Telnet batch: first file succeeds, second skipped; retry only pending."""

import sys
import tempfile
from contextlib import closing
import subprocess
import hashlib
from pathlib import Path
from test_zmodem_menu import transfer
from zmodem_host_fixture import install_zmodem_host
from member_fixture import login_member, register_in_order
from connection_fixture import tracked_connections
from test_board import Server
from test_members import PASSWORD
from test_telnet import Client as Telnet
from transfer_connectors import LineConnector
from zmodem_fixture import read_download_count


def _publish_batch_files(api):
    for i in (1, 2):
        data = ('payload' + str(i)).encode()
        ident = api.begin(len(data), hashlib.sha256(data).hexdigest(), str(i) + '.txt', 'test')
        api.write(ident, 0, data)
        api.finish(ident)


def _check_partial_batch(c, target, receiver, count):
    c.cmd('BATCH ADD 1')
    c.cmd('BATCH ADD 2')
    (target / '2.txt').write_bytes(b'keep this')
    c.cmd('BATCH SEND', b'16 GiB total.\r\n')
    code, out, err = transfer(c, receiver, ['--restricted', '--protect'], target)
    status = c.cmd('BATCH LIST')
    assert b'BATCH FILE 1 DONE' in status and b'BATCH FILE 2 PENDING' in status, status
    assert count(1) == 1 and count(2) == 0
    assert (target / '1.txt').read_bytes() == b'payload1' and (
        target / '2.txt'
    ).read_bytes() == b'keep this'


def _check_pending_retry(c, target, receiver, count):
    (target / '2.txt').unlink()
    c.cmd('BATCH SEND', b'16 GiB total.\r\n')
    code, out, err = transfer(c, receiver, ['--restricted', '--protect'], target)
    assert code == 0, (code, out, err)
    assert b'BATCH FILE 2 DONE' in c.cmd('BATCH LIST')
    assert count(1) == 1 and count(2) == 1
    assert b'BATCH COMPLETE' in c.cmd('BATCH SEND')


def run(binary, ctl, receiver, sender):
    binary, ctl, receiver, sender = map(
        lambda p: str(Path(p).resolve()), (binary, ctl, receiver, sender)
    )
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp)
        v = p / 'vault'
        spool = p / 'spool'
        target = p / 'target'
        spool.mkdir()
        target.mkdir()
        users = p / 'users'
        notes = p / 'notes'
        helper = p / 'helper'
        subprocess.run([ctl, 'init', str(v)], check=True, capture_output=True)
        install_zmodem_host(
            helper,
            root / 'scripts/zmodem_host.py',
            receiver,
            sender,
            spool,
            encoding=None,
            timeout=10,
        )
        with closing(Server(binary, notes, members=users, vault=v)) as seed:
            register_in_order(seed, ('alice',))
        s = Server(
            binary,
            notes,
            members=users,
            vault=v,
            menu=True,
            telnet=True,
            language='en',
            zhelper=helper,
        )
        with closing(s), tracked_connections() as track:
            c = track(Telnet(s.port))
            api = track(LineConnector('127.0.0.1', s.port, 'alice', PASSWORD))

            def count(i):
                api.protocol.send('FILESTATS ' + str(i))
                return read_download_count(api, end_prefix=b'END NEXT')

            _publish_batch_files(api)
            login_member(c, 'alice', PASSWORD)
            c.cmd('PAGER OFF')
            _check_partial_batch(c, target, receiver, count)
            _check_pending_retry(c, target, receiver, count)
    print(
        'PASS actual Telnet ZMODEM: partial completion, receipts, retry pending only, no double counting'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
