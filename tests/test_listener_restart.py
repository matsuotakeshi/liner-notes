"""Real TCP restart and occupied-port regression; no BBS data or root needed."""

from contextlib import ExitStack, closing
import os
from pathlib import Path
import socket
import subprocess
import sys
import threading

from connection_fixture import stop_peer


def start(binary, address, port):
    p = subprocess.Popen(
        [binary, '--bind', address, str(port)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    with ExitStack() as failed:
        failed.callback(p.stderr.close)
        failed.callback(p.stdout.close)
        lines = []
        try:
            reader = threading.Thread(target=lambda: lines.append(p.stdout.readline()), daemon=True)
            reader.start()
            reader.join(10)
            if lines and lines[0].startswith('LISTEN '):
                bound = announced_port(lines, address, port)
                failed.pop_all()
                return p, bound
        except BaseException:
            stop_peer(p, terminate_first=False)
            raise
        stop_peer(p, terminate_first=False)
        raise AssertionError((address, port, lines, p.stderr.read()))


def announced_port(lines, address, port):
    bound = int(lines[0].split()[-1])
    assert 0 < bound <= 65535 and (not port or port == bound), (port, lines)
    assert lines[0] == f'LISTEN {address} {bound}\n', lines
    return bound


def stop(p):
    with closing(p.stdout), closing(p.stderr):
        if p.poll() is None:
            stop_peer(p, terminate_first=True, initial_timeout=10)
        else:
            p.wait(timeout=10)
        errors = p.stderr.read()
        assert p.returncode == 0 and not errors, (p.returncode, errors)


def check_bind_collision(binary, address, port):
    collision = subprocess.run(
        [binary, '--bind', address, str(port)],
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert collision.returncode != 0 and not collision.stdout, collision
    assert f'listen setup failed: bind {address}:{port}:' in collision.stderr, collision.stderr
    if os.name != 'nt':
        assert 'errno=' in collision.stderr, collision.stderr
    else:
        assert 'Winsock error ' in collision.stderr, collision.stderr


def occupied_listener(binary, address, port):
    """A failed second bind must not disrupt an already accepted connection."""
    with socket.create_connection(('127.0.0.1', port), timeout=5) as peer:
        with peer.makefile('rb') as replies:
            assert replies.readline().startswith(b'RTBBS-PROBE ')
            peer.sendall(b'ECHO active')
            check_bind_collision(binary, address, port)
            peer.sendall(b' peer\r\nPING\r\nQUIT\r\n')
            assert replies.readline() == b'active peer\r\n'
            assert replies.readline() == b'PONG\r\n'
            assert replies.readline() == b'BYE\r\n'
            assert replies.read(1) == b''


def run(binary):
    binary = str(Path(binary).resolve())
    for address in ('127.0.0.1', '0.0.0.0'):
        port = 0
        for iteration in range(4):
            p, port = start(binary, address, port)
            with ExitStack() as pending:
                pending.callback(stop, p)
                if iteration == 0:
                    occupied_listener(binary, address, port)
                with socket.create_connection(('127.0.0.1', port), timeout=5) as client:
                    assert client.recv(4096).startswith(b'RTBBS-PROBE ')
                    client.sendall(b'PING\r\n')
                    assert client.recv(4096) == b'PONG\r\n'
                    # Server closes first. Client then acknowledges the FIN and
                    # closes, leaving the server-side connection in TIME_WAIT.
                    pending.close()
                    assert client.recv(4096) == b''
        print(
            f'PASS listener {address}: occupied-port diagnostic and four immediate restarts after accepted TCP sessions'
        )


if __name__ == '__main__':
    run(sys.argv[1])
