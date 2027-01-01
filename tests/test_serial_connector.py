"""Real PTYs: all binary byte values, fragmented Telnet, modem answer, BBS login."""

from contextlib import ExitStack, closing, contextmanager
from pathlib import Path
from unittest.mock import patch
import concurrent.futures
import os
import pty
import select
import socket
import subprocess
import sys
import tempfile
import termios
import time
from connection_fixture import receive_exact, stop_peer, tracked_connections
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
import serial_connector as sc
from test_board import Server


def receive(fd, expected, timeout=10):
    result = bytearray()
    end = time.monotonic() + timeout
    while expected not in result:
        left = end - time.monotonic()
        assert left > 0, bytes(result)
        assert select.select([fd], [], [], left)[0], bytes(result)
        data = os.read(fd, 8192)
        assert data
        result.extend(data)
    return bytes(result)


def check_platforms():
    assert sc.platform_profile('freebsd', 'freebsd15') == 'freebsd'
    assert sc.platform_profile('linux', 'linux') == 'linux'
    for requested, host in (('linux', 'freebsd15'), ('freebsd', 'linux'), ('auto', 'win32')):
        try:
            sc.platform_profile(requested, host)
        except ValueError:
            pass
        else:
            raise AssertionError('Mismatched or unsupported platform accepted')


def check_exclusive_access(path):
    # Failed ownership acquisition must not clear another owner's TIOCEXCL.
    with (
        patch.object(sc.fcntl, 'flock', side_effect=BlockingIOError('busy')),
        patch.object(sc.fcntl, 'ioctl') as ioctl,
    ):
        try:
            with sc.device(path, 115200, 'none'):
                raise AssertionError('Busy device acquired')
        except BlockingIOError:
            pass
        ioctl.assert_not_called()


def check_modem_answer(master, fd, pool):
    answer = pool.submit(sc.modem_answer, fd, 'ATE0', 2)
    receive(master, b'ATE0\r')
    os.write(master, b'OK\r\nRING\r\n')
    receive(master, b'ATA\r')
    os.write(master, b'CONNECT 115200\r')
    answer.result(timeout=3)


def check_telnet_relay(master, fd, pool):
    with tracked_connections() as track:
        with closing(socket.socket()) as listener:
            listener.bind(('127.0.0.1', 0))
            listener.listen()
            client = track(socket.create_connection(listener.getsockname()))
            peer, _ = listener.accept()
            track(peer)
        check_relay_bytes(master, fd, pool, client, peer)


def check_relay_bytes(master, fd, pool, client, peer):
    peer.settimeout(5)
    future = pool.submit(sc.relay, fd, client, timeout=5)
    codec = sc.Telnet()
    body = bytes(range(256)) * 32
    # Forced single-byte control fragments must not leak onto the PTY.
    for byte in b'\xff\xfb\x01\xff\xfb\x00':
        peer.sendall(bytes([byte]))
    assert receive_exact(peer, 3) == b'\xff\xfd\x01'
    assert receive_exact(peer, 3) == b'\xff\xfd\x00'
    peer.sendall(body.replace(b'\xff', b'\xff\xff'))
    assert receive(master, body) == body
    os.write(master, body)
    decoded = bytearray()
    while len(decoded) < len(body):
        raw = peer.recv(8192)
        assert raw, 'Serial relay EOF before the binary round trip finished'
        data, reply = codec.feed(raw)
        assert not reply
        decoded.extend(data)
    assert decoded == body
    peer.sendall(b'final message')
    peer.shutdown(socket.SHUT_WR)
    assert receive(master, b'final message') == b'final message'
    assert future.result(timeout=3) == 'BBS closed'


@contextmanager
def serial_line():
    with ExitStack() as cleanup:
        master, slave = pty.openpty()
        cleanup.callback(os.close, slave)
        cleanup.callback(os.close, master)
        yield master, slave, os.ttyname(slave)


def check_serial_line():
    with serial_line() as (master, slave, path):
        saved = termios.tcgetattr(slave)
        check_exclusive_access(path)
        with sc.device(path, 115200, 'none') as fd, concurrent.futures.ThreadPoolExecutor() as pool:
            check_modem_answer(master, fd, pool)
            check_telnet_relay(master, fd, pool)
        assert termios.tcgetattr(slave) == saved


def launch_connector(path, server):
    process = subprocess.Popen(
        [
            sys.executable,
            str(ROOT / 'scripts/serial_connector.py'),
            '--platform',
            sc.platform_profile(),
            '--device',
            path,
            '--port',
            str(server.port),
            '--flow',
            'none',
            '--ignore-carrier',
            '--once',
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    return process


def check_login_and_quit(master, process):
    receive(master, b'RTBBS-PROBE')
    os.write(master, b'REGISTER serialuser\r\n')
    receive(master, b'PASSWORD')
    os.write(master, b'serial-test-password\r\n')
    response = receive(master, b'LOGGED IN')
    assert b'serial-test-password' not in response
    os.write(master, b'PING\r\n')
    receive(master, b'PONG')
    os.write(master, b'QUIT\r\n')
    process.wait(timeout=8)
    assert process.returncode == 0, process.stderr.read()


def check_bbs_session(binary):
    with tempfile.TemporaryDirectory(prefix='serial73-') as tmp:
        station = Path(tmp)
        server = Server(
            str(Path(binary).resolve()), station / 'notes', members=station / 'members', telnet=True
        )
        with closing(server), serial_line() as (master, _, path):
            process = launch_connector(path, server)
            with closing(process.stdout), closing(process.stderr):
                try:
                    check_login_and_quit(master, process)
                finally:
                    if process.poll() is None:
                        stop_peer(process, terminate_first=True)


def run(binary):
    check_platforms()
    check_serial_line()
    check_bbs_session(binary)
    print(
        'PASS serial PTY: binary round trip, fragmented Telnet/hidden password, modem RING/ATA/CONNECT, EOF drain, termios restore, real BBS registration and logout'
    )


if __name__ == '__main__':
    run(sys.argv[1])
