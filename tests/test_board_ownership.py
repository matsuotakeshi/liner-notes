"""Management Core socket regression: delegated authority and durable ownership."""

from contextlib import closing, ExitStack
from pathlib import Path
import sqlite3
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows
from test_search import ids, results


def expect(client, command, expected):
    actual = cmd(client, command)
    assert actual == expected, (command, actual, expected)


def full(client):
    expect(client, "POST over quota", b"EDIT end with . or /CANCEL")
    client.send(b"body\n.\n")
    client.expect(b"ERR board full")


def check_restored_edits(start, root, first):
    for rebuild in (False, True):
        if rebuild:
            # Discard only the temporary station's working index checkpoint.
            with closing(sqlite3.connect(root / "notes.article-index.sqlite")) as index:
                index.execute("DELETE FROM checkpoint WHERE id=1")
                index.commit()
        with closing(start()) as server, ExitStack() as stack:
            for name in ("writer", "parent"):
                reader = stack.enter_context(closing(Client(server.port)))
                auth(reader, name)
                assert cmd(reader, "BOARD 3").startswith(b"BOARD 3")
                assert read(reader, first) == (0, "final-title", "unchanged body\r\n")
                assert ids(results(reader, "final-title")) == [first]
                assert not results(reader, "original")
                assert not results(reader, "revised")
                full(reader)
                if name == "writer":
                    expect(reader, f"RETITLE {first} denied", b"ERR article owner")


def register_board_members(start, admins):
    with closing(start()) as server:
        for name in ("admin", "parent", "child", "writer"):
            with closing(Client(server.port)) as client:
                auth(client, name, True)
    admins.write_text("1\n", encoding="ascii")


def delegate_boards(login):
    admin = login("admin")
    for value in (
        "2|1|all|all|Parent|parent",
        "3|2|all|all|Child|child",
        "4|1|all|all|Outside|outside",
    ):
        result = cmd(admin, "BOARDSET " + value)
        assert result.startswith(b"BOARD UPDATED"), result
    expect(admin, "SIGOP 2 2", b"SIGOP SET 2 2")
    parent = login("parent")
    expect(parent, "SIGOP 3 3", b"SIGOP SET 3 3")
    child = login("child")
    writer = login("writer")
    return parent, child, writer


def check_guest_scope(parent, child):
    expect(child, "SIGOP 3 4", b"ERR catalog syntax")
    expect(parent, "SIGOP 4 3", b"ERR catalog syntax")
    expect(parent, "BOARDGUEST 4 ON", b"ERR admin required")
    expect(parent, "BOARDGUEST 3 ON", b"BOARD GUEST SAVED")
    expect(child, "BOARDGUEST 3 OFF", b"BOARD GUEST SAVED")
    expect(parent, "BOARDGUEST 3 ON", b"BOARD GUEST SAVED")


def check_guest_write_failure(root, writer, child):
    # Fail an authorized update. The stored permission must survive restart.
    database = root / "notes.features.sqlite"
    assert database.is_file()
    with closing(sqlite3.connect(database)) as db:
        db.execute(
            "CREATE TRIGGER deny_change BEFORE UPDATE ON guest_boards "
            "WHEN NEW.id=3 BEGIN SELECT RAISE(ABORT,'fixture'); END"
        )
        db.commit()
        expect(writer, "BOARDGUEST 3 OFF", b"ERR admin required")
        expect(child, "BOARDGUEST 3 OFF", b"ERR settings storage")
        assert db.execute("SELECT value FROM guest_boards WHERE id=3").fetchone() == (1,)
        db.execute("DROP TRIGGER deny_change")
        db.commit()


def check_author_quota(writer, parent, child):
    result = cmd(writer, "BOARD 3")
    assert result.startswith(b"BOARD 3"), result
    first = post(writer, "ownership original", "unchanged body")
    full(writer)
    expect(writer, f"AUTHOR {first} 3 CONFIRM", b"ERR admin required")
    expect(parent, f"AUTHOR {first} 3 CONFIRM", f"AUTHOR CHANGED {first} 3".encode())
    second = post(writer, "ownership second", "second body")
    # Assigning the same author must not add another post to their quota.
    expect(parent, f"AUTHOR {first} 3 CONFIRM", f"AUTHOR CHANGED {first} 3".encode())
    result = cmd(child, "BOARD 3")
    assert result.startswith(b"BOARD 3"), result
    full(child)
    result = cmd(parent, "BOARD 3")
    assert result.startswith(b"BOARD 3"), result
    assert any(b"AUTHOR" in line for line in rows(parent, f"AUDIT ARTICLE {first}"))
    assert read(parent, first)[2] == "unchanged body\r\n"
    return first, second


def check_revoked_authority(login, parent, child, first):
    # Revoke direct assignment through its parent; use a fresh login so
    # this asserts persisted authority, not transport revocation timing.
    expect(parent, "SIGOP 3 NONE", b"SIGOP SET 3 0")
    child.close()
    child = login("child")
    expect(child, "BOARDGUEST 3 OFF", b"ERR admin required")
    expect(child, f"AUTHOR {first} 4 CONFIRM", b"ERR admin required")
    expect(parent, f"HIDE {first}", f"HIDDEN SAVED {first}".encode())
    expect(parent, f"AUTHOR {first} 4 CONFIRM", b"ERR admin required")
    expect(parent, f"RESTORE {first}", f"RESTORED {first}".encode())


def check_delegated_ownership(start, root):
    with closing(start()) as server, ExitStack() as stack:

        def login(name):
            client = stack.enter_context(closing(Client(server.port)))
            auth(client, name)
            return client

        parent, child, writer = delegate_boards(login)
        check_guest_scope(parent, child)
        check_guest_write_failure(root, writer, child)
        first, second = check_author_quota(writer, parent, child)
        check_revoked_authority(login, parent, child, first)
    return first, second


def check_transfer_after_restart(start, first, second):
    with closing(start()) as server, ExitStack() as stack:
        writer = stack.enter_context(closing(Client(server.port)))
        auth(writer, "writer")
        result = cmd(writer, "BOARD 3")
        assert result.startswith(b"BOARD 3"), result
        full(writer)
        assert read(writer, first)[2] == "unchanged body\r\n"
        assert read(writer, second)[2] == "second body\r\n"
        child = stack.enter_context(closing(Client(server.port)))
        auth(child, "child")
        result = cmd(child, "BOARD 3")
        assert result.startswith(b"BOARD 3"), result
        full(child)
        expect(child, "BOARDGUEST 3 OFF", b"ERR admin required")
        guest = stack.enter_context(closing(Client(server.port)))
        result = cmd(guest, "BOARD 3")
        assert result.startswith(b"BOARD 3"), result
        post(guest, "guest after restart", "guest body")
        # The old author's last remaining post moves to a new author after restart.
        admin = stack.enter_context(closing(Client(server.port)))
        auth(admin, "admin")
        expect(admin, f"AUTHOR {first} 2 CONFIRM", f"AUTHOR CHANGED {first} 2".encode())
        third = post(child, "available again", "new reply", first)
        full(child)
        assert read(child, third) == (first, "available again", "new reply\r\n")
    return third


def check_replayed_quota_and_retitle(start, first, third):
    with closing(start()) as server, ExitStack() as stack:
        for name in ("parent", "writer", "child"):
            reader = stack.enter_context(closing(Client(server.port)))
            auth(reader, name)
            assert cmd(reader, "BOARD 3").startswith(b"BOARD 3")
            full(reader)
            assert read(reader, first) == (0, "ownership original", "unchanged body\r\n")
            assert read(reader, third) == (first, "available again", "new reply\r\n")
        admin = stack.enter_context(closing(Client(server.port)))
        auth(admin, "admin")
        assert cmd(admin, "BOARD 3").startswith(b"BOARD 3")
        expect(admin, f"RETITLE {first} revised", f"RETITLED {first}".encode())
        expect(admin, f"RETITLE {first} final-title", f"RETITLED {first}".encode())


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix="board-ownership-") as directory:
        root = Path(directory)
        admins = root / "admins"

        def start():
            return Server(
                binary,
                root / "notes",
                members=root / "members",
                language="en",
                admins=admins if admins.exists() else None,
                options=["--max-user-posts", "1"],
            )

        register_board_members(start, admins)
        first, second = check_delegated_ownership(start, root)
        third = check_transfer_after_restart(start, first, second)
        check_replayed_quota_and_retitle(start, first, third)

        check_restored_edits(start, root, first)
    print("PASS: title search and transferred ownership after restart and index rebuild")
    print("PASS: guest posting authority checked before failed write and prior value restored")
    print("PASS: author transfer after restart, released quota and durable reply")
    print("PASS: delegated board management, author quota/audit and restart persistence")


if __name__ == "__main__":
    run(sys.argv[1])
