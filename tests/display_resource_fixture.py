"""Resource tree, validation, test profiles and socket probes."""

from pathlib import Path
import shutil
import socket
import subprocess


def login_member(client, name, password):
    """Start at the default menu prompt and return the reply after password entry."""
    client.until()
    client.cmd("LOGIN " + name, b"> ")
    return client.cmd(password)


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


def connect(runtime, args, interactive=True):
    with subprocess.Popen(
        [runtime, *args, "0"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    ) as server:
        try:
            ready = server.stdout.readline().decode().strip().split()
            assert ready[:2] == ["LISTEN", "127.0.0.1"], (
                ready,
                server.stderr.read() if server.poll() is not None else b"",
            )
            with socket.create_connection(("127.0.0.1", int(ready[2])), timeout=5) as sock:
                if interactive:
                    start = read_until(sock, b"> ")
                    sock.sendall(b"PING\r\n")
                    assert b"PONG\r\n" in read_until(sock, b"> ")
                    return start
                sock.sendall(b"PING\r\n")
                return read_until(sock, b"PONG\r\n")
        finally:
            server.terminate()
            server.wait(timeout=5)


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
