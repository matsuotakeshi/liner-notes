"""Resource tree, validation, test profiles and socket probes."""

from contextlib import closing, contextmanager
from pathlib import Path
import shutil
import socket
import subprocess

from connection_fixture import read_peer_line, station_client, stop_peer
from test_board import Server
from test_telnet import Client


@contextmanager
def station_terminal(runtime, board, members, language, options):
    """Keep one Telnet menu session open for the supplied station and display options."""
    server = Server(
        runtime,
        board,
        members=members,
        menu=True,
        telnet=True,
        language=language,
        options=options,
    )
    with station_client(server, Client) as client:
        yield client


def put(root, rel, data):
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(data, bytes):
        path.write_bytes(data)
    else:
        path.write_text(data, encoding="utf-8")


def validate(runtime, options):
    return subprocess.run(
        [runtime, "--check-display-resources", *options],
        capture_output=True,
        check=False,
        timeout=10,
    )


def read_until(sock, marker):
    data = b""
    while marker not in data:
        packet = sock.recv(4096)
        assert packet, data
        data += packet
    return data


@contextmanager
def display_listener(runtime, args):
    """Yield the announced loopback port and reap the test server before closing pipes."""
    server = subprocess.Popen(
        [runtime, *args, "0"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    with closing(server.stdout), closing(server.stderr):
        try:
            ready = read_peer_line(server.stdout, timeout=30).decode().strip().split()
            assert ready[:2] == ["LISTEN", "127.0.0.1"], (
                ready,
                server.stderr.read() if server.poll() is not None else b"",
            )
            yield int(ready[2])
        finally:
            stop_peer(server, terminate_first=True)


def connect(runtime, args, interactive=True):
    with display_listener(runtime, args) as port:
        with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
            if interactive:
                start = read_until(sock, b"> ")
                sock.sendall(b"PING\r\n")
                assert b"PONG\r\n" in read_until(sock, b"> ")
                return start
            sock.sendall(b"PING\r\n")
            return read_until(sock, b"PONG\r\n")


PROFILES = (
    "rtbbs",
    "mmm",
    "mash",
    "ktbbs",
    "big-model",
    "wani-bbs",
    "net-cock",
    "vs",
    "wwiv",
    "erika-k",
)


PROMPTS = (
    b"] > ",
    b"MAIN>> ",
    b"MAIN>> ",
    b"MAIN> ",
    b"BIG> ",
    b"/> ",
    b"Menu> ",
    b"VS> ",
    b"][General]: ",
    b"MAIN> ",
)


defaults = Path(__file__).resolve().parents[1] / "resources" / "default"


def stage_stock_display(runtime, root):
    installed = root / "bin" / Path(runtime).name
    installed.parent.mkdir()
    shutil.copy2(runtime, installed)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    return installed, stock
