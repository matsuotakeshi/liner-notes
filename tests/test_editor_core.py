"""Shared article/mail editor operations and durable drafts over real sockets."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile

from test_board import Server, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd
from test_preview import preview
from test_mail import read as read_mail


def check_title_undo(alice):
    assert cmd(alice, "POST original").startswith(b"EDIT ")
    alice.send("one needle needle\n日本語 needle\nlast\n".encode())
    initial = "one needle needle\r\n日本語 needle\r\nlast\r\n".encode()
    assert preview(alice)[2] == initial
    assert cmd(alice, "/TITLE changed") == b"DRAFT TITLE CHANGED"
    assert cmd(alice, "/TITLE changed") == b"DRAFT TITLE CHANGED"
    assert cmd(alice, "/UNDO") == b"DRAFT UNDONE"
    assert preview(alice)[1] == b"TITLE original"


def check_line_editing_and_save(alice):
    assert cmd(alice, "/EDITOR LINE").startswith(b"Line editor.")
    alice.send(b"S1-2 needle\n")
    assert b"one needle needle" in alice.line()
    assert "日本語 needle".encode() in alice.line()
    assert alice.line() == b"Matches: 3"
    alice.send(b"Q1-2\n")
    quoted = "> one needle needle\r\n> 日本語 needle\r\nlast\r\n".encode()
    assert preview(alice)[2] == quoted
    alice.send(b"D2-3\n")
    assert preview(alice)[2] == b"> one needle needle\r\n"
    assert cmd(alice, "/UNDO") == b"DRAFT UNDONE"
    assert preview(alice)[2] == quoted
    assert cmd(alice, "Q2-4") == b"ERR draft line"
    assert preview(alice)[2] == quoted
    assert cmd(alice, "/UNDO") == b"ERR no undo"
    assert cmd(alice, "/EDITOR BETA").startswith(b"Beta editor.")
    assert cmd(alice, "/SAVE").startswith(b"DRAFT STORED ")
    assert cmd(alice, "/CANCEL") == b"CANCELLED"
    return quoted


def check_separate_undo_history(bob):
    assert cmd(bob, "POST separate").startswith(b"EDIT ")
    assert cmd(bob, "/UNDO") == b"ERR no undo"
    assert preview(bob)[2] == b""
    assert cmd(bob, "/CANCEL") == b"CANCELLED"


def save_mail_draft(alice):
    assert cmd(alice, "MAIL SEND bob private").startswith(b"MAIL EDIT ")
    alice.send(b"private\nsecond\n")
    assert cmd(alice, "/INSERT 2 middle") == b"DRAFT LINE INSERTED"
    assert cmd(alice, "/UNDO") == b"DRAFT UNDONE"
    assert preview(alice)[2] == b"private\r\nsecond\r\n"
    assert cmd(alice, "/REPLACE 2 changed") == b"DRAFT LINE REPLACED"
    assert cmd(alice, "/SAVE").startswith(b"MAIL DRAFT SAVED")


def check_restored_post(alice, bob, quoted):
    assert cmd(alice, "RESUME").startswith(b"DRAFT RESUMED")
    assert preview(alice)[2] == quoted
    assert cmd(alice, "/UNDO") == b"ERR no undo"
    assert cmd(alice, ".") == b"SAVED 1"
    assert read(bob, 1)[2].encode() == quoted


def check_restored_mail(alice, bob):
    assert cmd(alice, "MAIL RESUME").startswith(b"MAIL DRAFT ")
    assert preview(alice)[2] == b"private\r\nchanged\r\n"
    assert cmd(alice, "/UNDO") == b"ERR no undo"
    assert cmd(alice, ".") == b"MAIL SENT 1"
    message = read_mail(bob, 1)
    assert b"private" in message and b"changed" in message and b"middle" not in message


def scenario(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix="editor-core-") as directory:
        root = Path(directory)
        options = ["--database", str(root / "store.sqlite")] if sqlite else []

        def start():
            return Server(
                binary, root / "notes", members=root / "members", language="en", options=options
            )

        with (
            closing(start()) as server,
            closing(Client(server.port)) as alice,
            closing(Client(server.port)) as bob,
        ):
            auth(alice, "alice", True)
            auth(bob, "bob", True)
            check_title_undo(alice)
            quoted = check_line_editing_and_save(alice)
            check_separate_undo_history(bob)
            save_mail_draft(alice)
        with (
            closing(start()) as server,
            closing(Client(server.port)) as alice,
            closing(Client(server.port)) as bob,
        ):
            auth(alice, "alice")
            auth(bob, "bob")
            check_restored_post(alice, bob, quoted)
            check_restored_mail(alice, bob)
        print(
            "PASS: editor article/mail mutations, search, undo isolation and restart",
            "SQLite" if sqlite else "journal",
        )


if __name__ == "__main__":
    executable = str(Path(sys.argv[1]).resolve())
    for authoritative in (False, True):
        scenario(executable, authoritative)
