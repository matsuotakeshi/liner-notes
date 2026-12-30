"""Real-socket document and article import regression against an isolated SQLite DB."""

from contextlib import closing, ExitStack
from pathlib import Path
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows
from test_mail import send as mail_send
from test_mail_draft import info as mail_draft


def preview(client, command="BUFFER"):
    assert cmd(client, command) == b"DOCUMENT EDIT"
    result = b"\n".join(rows(client, "/PREVIEW", b"END"))
    assert cmd(client, "/CANCEL") == b"CANCELLED"
    return result


def register_members(start, admins):
    with closing(start()) as server:
        for name in ("admin", "alice", "bob"):
            with closing(Client(server.port)) as client:
                auth(client, name, True)
    admins.write_text("1\n", encoding="utf-8")


def connect_members(stack, server):
    admin, alice, bob, guest = [stack.enter_context(closing(Client(server.port))) for _ in range(4)]
    for client, name in ((admin, "admin"), (alice, "alice"), (bob, "bob")):
        auth(client, name)
    return admin, alice, bob, guest


def check_guest(guest):
    assert cmd(guest, "BUFFER") == b"ERR login required"
    assert cmd(guest, "BIOEDIT") == b"ERR login required"


def check_read_only_import(admin, alice, bob):
    assert (
        cmd(admin, "BOARDSET 2|1|all|u1|Read only|Import without posting") == b"BOARD UPDATED 2"
    )
    assert cmd(admin, "BOARD 2").startswith(b"BOARD 2")
    parent = post(admin, "parent", "Imported parent body")
    child = post(admin, "child", "Imported child body", parent)
    assert cmd(alice, "BOARD 2").startswith(b"BOARD 2")
    assert cmd(alice, "POST blocked") == b"ERR posting denied"
    assert cmd(alice, f"GET {parent}") == b"ARTICLE IMPORTED TO BUFFER"
    assert b"Imported parent body" in preview(alice)
    assert b"Imported parent body" not in preview(admin)
    assert b"Imported parent body" not in preview(bob)
    return parent, child


def check_biography(alice):
    assert cmd(alice, "BIOEDIT") == b"DOCUMENT EDIT"
    for n in range(20):
        alice.send((f"Biography line {n} " + "x" * 50 + "\n").encode())
    assert cmd(alice, "/SAVE") == b"PROFILE SAVED"
    assert b"Biography line 19" in preview(alice, "BIOEDIT")
    assert b"Imported parent body" in preview(alice)


def check_import_scope(admin, alice, parent, child):
    assert cmd(admin, f"HIDE {parent}").startswith(b"HIDDEN SAVED")
    assert cmd(alice, f"GET {child}") == b"ERR no article"
    assert cmd(admin, f"GET {child}") == b"ERR no article"  # no admin import override
    assert b"Imported parent body" in preview(alice)
    assert cmd(admin, f"RESTORE {parent}").startswith(b"RESTORED")
    assert cmd(alice, f"GET {child}") == b"ARTICLE IMPORTED TO BUFFER"
    assert cmd(alice, "BOARD 1").startswith(b"BOARD 1")
    assert cmd(alice, f"GET {child}") == b"ERR no article"  # current-board scope
    assert b"Imported child body" in preview(alice)


def save_drafts(alice):
    assert cmd(alice, "POST saved article draft").startswith(b"EDIT ")
    alice.send(b"article draft kept\n")
    article_draft = cmd(alice, "/SAVE")
    assert article_draft.startswith(b"DRAFT STORED "), article_draft
    assert cmd(alice, "/CANCEL") == b"CANCELLED"
    assert cmd(alice, "MAIL SEND bob saved mail draft").startswith(b"MAIL EDIT ")
    alice.send(b"mail draft kept\n")
    assert cmd(alice, "/SAVE") == b"MAIL DRAFT SAVED"
    mail_revision = mail_draft(alice)
    assert cmd(alice, "MAIL EXIT") == b"MAIL CLOSED"
    return article_draft, mail_revision


def check_drafts(alice, article_draft, mail_revision):
    assert cmd(alice, "DRAFT") == article_draft
    assert mail_draft(alice) == mail_revision
    assert cmd(alice, "MAIL EXIT") == b"MAIL CLOSED"


def check_editor_buffer(alice, article_draft, mail_revision):
    # Transfer the current editor body without ending that editor.
    assert cmd(alice, "BUFFER CLEAR") == b"PROFILE SAVED"
    assert cmd(alice, "BUFFER") == b"DOCUMENT EDIT"
    alice.send(b"New shared Japanese " + "日本語".encode() + b"\n")
    assert cmd(alice, "/TOBUFFER") == b"PROFILE SAVED"
    assert cmd(alice, "/CANCEL") == b"CANCELLED"
    assert "日本語".encode() in preview(alice)
    check_drafts(alice, article_draft, mail_revision)


def check_private_import(admin, alice, bob, article_draft, mail_revision):
    # Importing private mail changes only the common buffer, not either draft.
    message = mail_send(bob, "alice", "buffer source", "Private imported mail")
    assert cmd(alice, f"MAIL GET {message}") == b"MAIL IMPORTED TO BUFFER"
    assert cmd(alice, "MAIL EXIT") == b"MAIL CLOSED"
    assert b"Private imported mail" in preview(alice)
    assert b"Private imported mail" not in preview(admin)
    check_drafts(alice, article_draft, mail_revision)


def check_after_restart(start, article_draft, mail_revision, child):
    with closing(start()) as server, closing(Client(server.port)) as alice:
        auth(alice, "alice")
        assert b"Private imported mail" in preview(alice)
        assert b"Biography line 19" in preview(alice, "BIOEDIT")
        check_drafts(alice, article_draft, mail_revision)
        assert cmd(alice, "BOARD 2").startswith(b"BOARD 2")
        assert cmd(alice, f"GET {child}") == b"ERR no article"
        assert b"Private imported mail" in preview(alice)
        assert cmd(alice, "BUFFER CLEAR") == b"PROFILE SAVED"
        assert b"Private imported mail" not in preview(alice)
        assert b"Biography line 19" in preview(alice, "BIOEDIT")


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix="editor-documents-") as directory:
        root = Path(directory)
        admins = root / "admins"

        def start():
            return Server(
                binary,
                root / "notes",
                members=root / "members",
                admins=admins if admins.exists() else None,
                language="en",
                options=["--database", str(root / "liner.sqlite")],
            )

        register_members(start, admins)
        with closing(start()) as server, ExitStack() as stack:
            admin, alice, bob, guest = connect_members(stack, server)
            check_guest(guest)
            parent, child = check_read_only_import(admin, alice, bob)
            check_biography(alice)
            check_import_scope(admin, alice, parent, child)
            article_draft, mail_revision = save_drafts(alice)
            check_editor_buffer(alice, article_draft, mail_revision)
            check_private_import(admin, alice, bob, article_draft, mail_revision)
            assert cmd(admin, f"WITHDRAW {parent} CONFIRM").startswith(b"WITHDRAW SAVED")
        check_after_restart(start, article_draft, mail_revision, child)
    print(
        "PASS editor documents: private buffer/bio, read-only imports, hidden descendants, drafts and restart"
    )


if __name__ == "__main__":
    run(sys.argv[1])
