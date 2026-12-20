"""Independent RTBOARD fixtures for replay, append and failed startup."""

import os
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from test_board import Server, post, read, reject_store
from test_runtime import Client, test_wait_timeout
from test_search import ids, results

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


def refused_start(binary, path, message):
    result = subprocess.run(
        [binary, "0", str(path)],
        capture_output=True,
        timeout=test_wait_timeout("LINER_TEST_STOP_TIMEOUT", 5),
    )
    assert result.returncode != 0 and message in result.stderr, (path, result.stderr)


def check_index_replay(binary, root):
    path = root / "indexed"
    index = root / "indexed.article-index.sqlite"
    parent = b"RTBOARD4" + record(4, 1, 0, b"Root", b"base\r\n", 42)
    original = parent + record(4, 2, 1, b"Before", b"first\r\n", 43)
    path.write_bytes(original)
    for _ in range(2):
        server = Server(binary, path)
        client = Client(server.port)
        try:
            assert read(client, 2) == (1, "Before", "first\r\n")
            assert ids(results(client, "Before")) == [2]
        finally:
            client.close()
            server.close()
        assert path.read_bytes() == original

    # Reject invalid metadata on a cache hit, including a flag that would narrow to -1.
    expected = (2, 4, 0)
    for version, flag in ((6, 0), (4, 0xFFFFFFFF)):
        with sqlite3.connect(index) as db:
            (meta,) = db.execute("SELECT metadata FROM checkpoint WHERE id=1").fetchone()
            assert struct.unpack("=III", meta) == expected
            expected = (2, version, flag)
            db.execute(
                "UPDATE checkpoint SET metadata=? WHERE id=1",
                (struct.pack("=III", *expected),),
            )
        db.close()
        refused_start(binary, path, b"board: cannot open/lock/validate store")
        assert path.read_bytes() == original

    # The same size with different valid bytes must invalidate that checkpoint.
    changed = parent + record(4, 2, 1, b"Second", b"later\r\n", 43)
    assert len(changed) == len(original)
    path.write_bytes(changed)
    server = Server(binary, path)
    client = Client(server.port)
    try:
        assert read(client, 2) == (1, "Second", "later\r\n")
        assert not results(client, "Before") and not results(client, "first")
        assert ids(results(client, "Second")) == [2]
        assert ids(results(client, "later")) == [2]
        assert post(client, "Follow", "reply", 2) == 3
    finally:
        client.close()
        server.close()
    assert path.read_bytes().startswith(changed)
    server = Server(binary, path)
    client = Client(server.port)
    try:
        assert read(client, 3) == (2, "Follow", "reply\r\n")
        assert ids(results(client, "Follow")) == [3]
    finally:
        client.close()
        server.close()
    print("PASS: article checkpoint validation, same-size replay, search and nested reply")


def check_sidecars(binary, root):
    original = b"RTBOARD5" + record(4, 1, 0, b"Root", b"old\r\n", 42)
    journals = {
        ".boardpolicy": b"LNBDP001",
        ".boardmoves": b"LNBMOV01",
        ".boardaccess": b"LNBACC01",
    }
    for suffix in journals:
        for damage in ("missing", "short"):
            path = root / (damage + suffix + "-board")
            path.write_bytes(original)
            for name, header in journals.items():
                if name != suffix:
                    Path(str(path) + name).write_bytes(header)
                elif damage == "short":
                    Path(str(path) + name).write_bytes(header[:-1])
            refused_start(binary, path, b"board policy: missing required stage60 sidecar")
            assert path.read_bytes() == original
            for name, header in journals.items():
                side = Path(str(path) + name)
                if name == suffix and damage == "missing":
                    assert not side.exists()
                else:
                    assert side.read_bytes() == (header[:-1] if name == suffix else header)

    path = root / "complete"
    path.write_bytes(original)
    for name, header in journals.items():
        Path(str(path) + name).write_bytes(header)
    server = Server(binary, path)
    client = Client(server.port)
    try:
        assert read(client, 1) == (0, "Root", "old\r\n")
        assert post(client, "Reply", "new", 1) == 2
    finally:
        client.close()
        server.close()
    assert path.read_bytes().startswith(original)
    print("PASS: RTBOARD5 required journals, six refused starts and intact append")


def check_locked_store(binary, root):
    import fcntl

    path = root / "locked"
    original = b"RTBOARD4" + record(4, 1, 0, b"Root", b"held\r\n", 1)
    path.write_bytes(original)
    with path.open("r+b") as owner:
        # Closing any descriptor for this file in this process would release the lock.
        fcntl.lockf(owner, fcntl.LOCK_EX | fcntl.LOCK_NB)
        refused_start(binary, path, b"board: cannot open/lock/validate store")
    assert path.read_bytes() == original
    server = Server(binary, path)
    client = Client(server.port)
    try:
        assert read(client, 1) == (0, "Root", "held\r\n")
    finally:
        client.close()
        server.close()
    assert path.read_bytes() == original
    print("PASS: article writer lock refusal and reopen after release")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="board-records-") as directory:
        root = Path(directory)
        for version in range(1, 5):
            check_append(binary, root, version)
        check_rejection(binary, root)
        check_index_replay(binary, root)
        check_sidecars(binary, root)
        if os.name == "posix":
            check_locked_store(binary, root)
    print("PASS: RTBOARD 1-4 byte layout, mixed replay and seven unchanged rejected stores")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
