"""Independent RTBOARD fixtures for replay, append and failed startup."""

from pathlib import Path
import struct
import sys
import tempfile

from test_board import Server, post, read, reject_store
from test_runtime import Client

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from notes_compact import sealed


def record(version, number, parent, title, body, created, *, compact=False):
    encoded = number | (0x80000000 if compact else 0)
    row = struct.pack("<IIII", encoded, parent, len(title), len(body))
    row += title.ljust(80, b"\0") + (body if compact else body.ljust(1024, b"\0"))
    if version >= 2:
        row += struct.pack("<Q", created)
    if version >= 3:
        row += b"guest".ljust(32, b"\0")
    if version == 4:
        row += struct.pack("<I", 1)
    return sealed(row)


def lines(size):
    if size <= 512:
        return "x" * (size - 2)
    return "x" * 500 + "\n" + "y" * (size - 504)


def check_append(binary, root, version):
    path = root / f"board-{version}"
    # Include a 64-bit timestamp and a short compact record left by offline maintenance.
    original = f"RTBOARD{version}".encode() + record(
        version, 1, 0, b"Root", b"old\r\n", 0x100000001, compact=version == 4
    )
    path.write_bytes(original)
    sizes = (1024, 1025, 3) if version == 4 else (1024,)
    server = Server(binary, path)
    client = Client(server.port)
    try:
        assert read(client, 1) == (0, "Root", "old\r\n")
        for number, size in enumerate(sizes, 2):
            assert post(client, "Reply", lines(size), 1) == number
    finally:
        client.close()
        server.close()

    saved = path.read_bytes()
    assert saved.startswith(original)
    offset = len(original)
    for number, size in enumerate(sizes, 2):
        body = lines(size).replace("\n", "\r\n").encode() + b"\r\n"
        assert len(body) == size
        created = 0
        if version >= 2:
            created = struct.unpack_from("<Q", saved, offset + 96 + max(size, 1024))[0]
            assert 0 < created <= 253402300799
        expected = record(version, number, 1, b"Reply", body, created, compact=size > 1024)
        assert saved[offset : offset + len(expected)] == expected, (version, size)
        offset += len(expected)
    assert offset == len(saved)

    # A new path has no saved index, so startup must replay every record.
    copy = root / f"replay-{version}"
    copy.write_bytes(saved)
    server = Server(binary, copy)
    client = Client(server.port)
    try:
        for number, size in enumerate(sizes, 2):
            assert read(client, number) == (
                1,
                "Reply",
                lines(size).replace("\n", "\r\n") + "\r\n",
            )
    finally:
        client.close()
        server.close()
    assert copy.read_bytes() == saved


def check_rejection(binary, root):
    valid = record(4, 1, 0, b"t", b"body", 1, compact=True)
    invalid = (
        (3, record(3, 1, 0, b"t", b"body", 1, compact=True)),
        (4, valid[:-1]),
        (4, valid[:-1] + bytes([valid[-1] ^ 1])),
        (4, record(4, 1, 1, b"t", b"body", 1)),
        (4, record(4, 2, 0, b"t", b"body", 1)),
        (4, record(4, 1, 0, b"t", b"body", 253402300800)),
        (4, record(4, 1, 0, b"t", b"a\0b", 1, compact=True)),
    )
    for index, (version, row) in enumerate(invalid):
        path = root / f"invalid-{index}"
        path.write_bytes(f"RTBOARD{version}".encode() + row)
        reject_store(binary, path)


def run(binary):
    with tempfile.TemporaryDirectory(prefix="board-records-") as directory:
        root = Path(directory)
        for version in range(1, 5):
            check_append(binary, root, version)
        check_rejection(binary, root)
    print("PASS: RTBOARD 1-4 byte layout, mixed replay and seven unchanged rejected stores")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
