"""Independent RTBOARD fixtures for replay, append and failed startup."""

from contextlib import closing
import os
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from test_board import Server, post, read, reject_store
from test_members import auth
from test_runtime import Client, test_wait_timeout
from test_stage58 import cmd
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


def check_cached_restarts(binary, path, original):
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


def check_rejected_metadata(binary, path, index, original):
    # Reject invalid metadata on a cache hit, including a flag that would narrow to -1.
    expected = (2, 4, 0)
    for version, flag in ((6, 0), (4, 0xFFFFFFFF)):
        with closing(sqlite3.connect(index)) as db, db:
            (meta,) = db.execute("SELECT metadata FROM checkpoint WHERE id=1").fetchone()
            assert struct.unpack("=III", meta) == expected
            expected = (2, version, flag)
            db.execute(
                "UPDATE checkpoint SET metadata=? WHERE id=1",
                (struct.pack("=III", *expected),),
            )
        refused_start(binary, path, b"board: cannot open/lock/validate store")
        assert path.read_bytes() == original


def check_same_size_replacement(binary, path, parent, original):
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


def check_reindexed_reply(binary, path):
    server = Server(binary, path)
    client = Client(server.port)
    try:
        assert read(client, 3) == (2, "Follow", "reply\r\n")
        assert ids(results(client, "Follow")) == [3]
    finally:
        client.close()
        server.close()


def check_index_replay(binary, root):
    path = root / "indexed"
    index = root / "indexed.article-index.sqlite"
    parent = b"RTBOARD4" + record(4, 1, 0, b"Root", b"base\r\n", 42)
    original = parent + record(4, 2, 1, b"Before", b"first\r\n", 43)
    path.write_bytes(original)
    check_cached_restarts(binary, path, original)
    check_rejected_metadata(binary, path, index, original)
    check_same_size_replacement(binary, path, parent, original)
    check_reindexed_reply(binary, path)
    print("PASS: article checkpoint validation, same-size replay, search and nested reply")


def deep_thread():
    # The ancestry walk from 140 to 2 exceeds the working index's 128 cells.
    return (
        b"RTBOARD4"
        + b"".join(record(4, n, n - 1, b"Item", b"text\r\n", n) for n in range(1, 141))
        + record(4, 141, 0, b"Other", b"separate\r\n", 141)
    )


def check_deep_move(binary, root):
    path = root / "deep"
    members = root / "deep-members"
    admins = root / "deep-admins"
    # Include both sides of the branch after earlier ancestors leave the index.
    original = (
        deep_thread()
        + record(4, 142, 1, b"Sibling", b"stay\r\n", 142)
        + record(4, 143, 14, b"Distant", b"move\r\n", 143)
        + record(4, 144, 16, b"Boundary", b"move\r\n", 144)
        + record(4, 145, 142, b"Neighbor", b"stay\r\n", 145)
    )
    path.write_bytes(original)
    with closing(Server(binary, path, members=members)) as server:
        with closing(Client(server.port)) as client:
            auth(client, "admin", True)
    admins.write_text("1\n", encoding="ascii")

    for replay in (False, True):
        with closing(Server(binary, path, members=members, admins=admins)) as server:
            with closing(Client(server.port)) as client:
                auth(client, "admin")
                if not replay:
                    for number in (2, 3):
                        command = f"BOARDSET {number}|1|all|member|Board{number}|test"
                        assert cmd(client, command) == f"BOARD UPDATED {number}".encode()
                    assert cmd(client, "MOVE 1 2 CONFIRM") == b"THREAD MOVED 1 2"
                assert read(client, 141) == (0, "Other", "separate\r\n")
                assert cmd(client, "BOARD 2").startswith(b"BOARD 2 ")
                if not replay:
                    assert read(client, 140) == (139, "Item", "text\r\n")
                    assert cmd(client, "MOVEBRANCH 2 3 CONFIRM") == b"THREAD MOVED 2 3"
                assert read(client, 1) == (0, "Item", "text\r\n")
                assert read(client, 142) == (1, "Sibling", "stay\r\n")
                assert read(client, 145) == (142, "Neighbor", "stay\r\n")
                assert cmd(client, "READ 143") == b"ERR no article"
                assert cmd(client, "READ 140") == b"ERR no article"
                assert cmd(client, "BOARD 3").startswith(b"BOARD 3 ")
                assert read(client, 2) == (0, "Item", "text\r\n")
                assert read(client, 140) == (139, "Item", "text\r\n")
                assert read(client, 143) == (14, "Distant", "move\r\n")
                assert read(client, 144) == (16, "Boundary", "move\r\n")
                assert cmd(client, "READ 145") == b"ERR no article"
        # Policy activation may update the format marker, never the article records.
        assert path.read_bytes()[8:] == original[8:]
    print("PASS: whole thread and deep branch moves across index eviction and restart")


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
        check_deep_move(binary, root)
        if os.name == "posix":
            check_locked_store(binary, root)
    print("PASS: RTBOARD 1-4 byte layout, mixed replay and seven unchanged rejected stores")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
