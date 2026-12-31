"""Telnet menu path for X/Y transfer connectors and trusted receipt protocol."""

from contextlib import closing
import pathlib
import sys
import tempfile
import subprocess
import hashlib
from connection_fixture import tracked_connections
from member_fixture import login_member, register_in_order
from test_board import Server
from test_telnet import Client as Telnet
from test_members import PASSWORD
from test_zmodem_menu import transfer
from transfer_peer_fixture import send_xy, receive_xy, transfer_legacy
from zmodem_host_fixture import write_transfer_helper

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import LineConnector


def _start_verified_download(c, api, ident, payload, p):
    assert api.info(ident) == (len(payload), hashlib.sha256(payload).hexdigest())
    dest = p / ('target' + str(ident))
    dest.mkdir()
    c.cmd('DOWNLOAD ' + str(ident), b'selected protocol.\r\n')
    return dest


def _check_xy_roundtrips(c, api, sender, receiver, origin, p):
    for ident, mode in enumerate(('XMODEM', 'YMODEM'), 1):
        name = 'xy' + str(ident) + '.bin'
        payload = bytes(range(256)) * 19 + b'last\x1a'
        (origin / name).write_bytes(payload)
        c.cmd('protocol ' + mode.lower())
        args = (
            '-|' + name + '|' + str(len(payload)) + '|description'
            if mode == 'XMODEM'
            else '-|description'
        )
        c.cmd('UPLOAD ' + args, b'selected protocol.\r\n')
        code, out, err = send_xy(c, sender, origin, name, xmodem=mode == 'XMODEM')
        assert code == 0 and b'transfer completed' in out, (code, out, err)
        dest = _start_verified_download(c, api, ident, payload, p)
        code, out, err = receive_xy(c, receiver, dest, name, xmodem=mode == 'XMODEM')
        assert code == 0 and b'transfer completed' in out, (code, out, err)
        got = (dest / name).read_bytes()
        assert got[: len(payload)] == payload
        api.protocol.send('FILEHISTORY ' + str(ident))
        lines = []
        while True:
            row = api.protocol.line()
            lines.append(row)
            if row.startswith(b'END NEXT '):
                break
        assert any(
            row.startswith(b'DOWNLOADROW ') and row.endswith(mode.encode()) for row in lines
        ), lines


def _check_wildcard_batch(c, receiver, p):
    result = c.cmd('BATCH MATCH xy?.bin')
    assert b'Selected 2' in result, result
    dest = p / 'batch'
    dest.mkdir()
    c.cmd('BATCH SEND', b'selected protocol.\r\n')
    code, out, err = transfer(c, receiver, ['--ymodem', '--protect'], dest)
    assert code == 0 and b'transfer completed' in out, (code, out, err)
    assert len(list(dest.iterdir())) == 2


def _check_legacy_peers(c, api, origin, root, p):
    for ident, (mode, code) in enumerate((('YMODEM-G', 'g'), ('MLINK', 'm'), ('TEXT', 't')), 3):
        name = 'legacy' + str(ident) + '.txt'
        payload = b'Mixed text\r\nAll lines\r\n' if code == 't' else bytes(range(256)) * 9 + b'end'
        (origin / name).write_bytes(payload)
        c.cmd('PROTOCOL ' + mode)
        args = '-|' + name + '|0|description' if code == 't' else '-|description'
        c.cmd('UPLOAD ' + args, b'selected protocol.\r\n')
        status, out, err = transfer_legacy(c, root, code, 'send', name, origin)
        assert status == 0 and b'transfer completed' in out, (status, out, err)
        dest = _start_verified_download(c, api, ident, payload, p)
        status, out, err = transfer_legacy(c, root, code, 'receive', name, dest)
        assert status == 0 and b'transfer completed' in out, (status, out, err)
        assert (dest / name).read_bytes() == payload


def run(binary, ctl, receiver, sender):
    binary, ctl, receiver, sender = [
        str(pathlib.Path(x).resolve()) for x in (binary, ctl, receiver, sender)
    ]
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='legacy-menu61-') as d:
        p = pathlib.Path(d)
        v = p / 'vault'
        m = p / 'members'
        b = p / 'board'
        spool = p / 'spool'
        spool.mkdir()
        origin = p / 'origin'
        origin.mkdir()
        subprocess.run([ctl, 'init', str(v)], check=True, capture_output=True)
        helper = write_transfer_helper(p, root, receiver, sender, spool, timeout=15)
        with closing(Server(binary, b, members=m, vault=v)) as s:
            register_in_order(s, ('admin',))
        admins = p / 'admins'
        admins.write_text('1\n')
        s = Server(
            binary,
            b,
            members=m,
            vault=v,
            admins=admins,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
        )
        with closing(s), tracked_connections() as track:
            c = track(Telnet(s.port))
            api = track(LineConnector('127.0.0.1', s.port, 'admin', PASSWORD))
            login_member(c, 'admin', PASSWORD)
            _check_xy_roundtrips(c, api, sender, receiver, origin, p)
            _check_wildcard_batch(c, receiver, p)
            _check_legacy_peers(c, api, origin, root, p)
            assert b'PONG' in c.cmd('PING')
    print('PASS Telnet X/Y/G/M-LINK/TEXT upload/download, wildcard batch and receipt protocol')


if __name__ == '__main__':
    run(*sys.argv[1:])
