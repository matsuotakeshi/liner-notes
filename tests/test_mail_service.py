"""Mail composition boundary: live recipient policy, restart and lower quotas."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile

from test_board import Server
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd
from test_mail import listing, read
from test_mail_draft import info


def register_members(binary, board, members, admins):
    server = Server(binary, board, members=members)
    try:
        for name in ("alice", "bob", "admin"):
            with closing(Client(server.port)) as client:
                auth(client, name, True)
    finally:
        server.close()
    admins.write_text("3\n", encoding="utf-8")


def save_draft(alice):
    assert cmd(alice, "MAIL SEND bob original") == b"MAIL EDIT end with . or /CANCEL"
    alice.send(b"private draft longer than sixteen bytes\n")
    assert cmd(alice, "/SAVE") == b"MAIL DRAFT SAVED"
    revision = info(alice)
    return revision


def check_refused_send(alice, admin, revision):
    assert cmd(alice, "MAIL RESUME").startswith(b"MAIL DRAFT ")
    assert cmd(admin, "SUSPEND 2") == b"SUSPENDED 2"
    assert cmd(alice, ".") == b"MAIL ERROR unavailable"
    # Failed send leaves the editor and durable draft intact.
    assert cmd(alice, "/CANCEL") == b"CANCELLED"
    assert info(alice) == revision
    assert cmd(alice, "MAIL RESUME") == b"MAIL ERROR unavailable"
    assert cmd(admin, "MAIL RESUME") == b"MAIL ERROR unavailable"
    assert cmd(admin, "RESUME 2") == b"RESUMED 2"


def check_suspended_recipient(binary, board, accounts):
    server = Server(binary, board, **accounts)
    try:
        with closing(Client(server.port)) as alice, closing(Client(server.port)) as admin:
            auth(alice, "alice")
            auth(admin, "admin")
            revision = save_draft(alice)
            check_refused_send(alice, admin, revision)
            with closing(Client(server.port)) as bob:
                auth(bob, "bob")
                assert not any(row.startswith(b"MAIL ROW") for row in listing(bob))
    finally:
        server.close()
    return revision


def check_disabled_mail(binary, board, accounts):
    # Disabling mail does not discard the actor's saved draft.
    server = Server(binary, board, options=["--disable", "mail"], **accounts)
    try:
        with closing(Client(server.port)) as alice:
            auth(alice, "alice")
            assert cmd(alice, "MAIL RESUME") == b"ERR feature disabled"
    finally:
        server.close()


def check_lower_quota(binary, board, accounts, root, revision):
    limits = root / "limits.conf"
    limits.write_text("body_bytes=16\n", encoding="utf-8")
    server = Server(binary, board, options=["--limits", str(limits)], **accounts)
    try:
        with closing(Client(server.port)) as alice:
            auth(alice, "alice")
            assert info(alice) == revision
            # Existing content remains resumable, but new writes obey the
            # current quota without consuming the durable draft on refusal.
            assert cmd(alice, "MAIL RESUME").startswith(b"MAIL DRAFT ")
            response = cmd(alice, ".")
            assert response == b"ERR body limit", response
            response = cmd(alice, "/SAVE")
            assert response == b"ERR body limit", response
            assert cmd(alice, "/CANCEL") == b"CANCELLED"
            assert info(alice) == revision
    finally:
        server.close()


def deliver_saved_draft(alice, bob):
    assert cmd(alice, "MAIL RESUME").startswith(b"MAIL DRAFT ")
    assert cmd(alice, ".") == b"MAIL SENT 1"
    assert cmd(alice, "MAIL RESUME") == b"MAIL ERROR unavailable"
    assert b"private draft longer than sixteen bytes" in read(bob, 1)


def save_private_reply(admin, alice, bob):
    assert cmd(admin, "MAIL REPLY 1") == b"MAIL ERROR unavailable"
    assert cmd(alice, "MAIL REPLY 1") == b"MAIL ERROR unavailable"
    assert cmd(bob, "MAIL REPLY 1").startswith(b"MAIL EDIT ")
    bob.send(b"reply body\n")
    assert cmd(bob, "/SAVE") == b"MAIL DRAFT SAVED"
    reply_revision = info(bob)
    return reply_revision


def check_deleted_parent(alice, bob, reply_revision):
    assert cmd(alice, "MAIL DELETE 1").startswith(b"MAIL DELETE CONFIRM")
    assert cmd(alice, "Y") == b"MAIL DELETED 1"
    assert cmd(bob, "MAIL RESUME") == b"MAIL ERROR unavailable"
    assert info(bob) == reply_revision
    assert cmd(bob, f"MAIL DRAFT DELETE {reply_revision}") == b"MAIL DRAFT DELETED"


def check_delivery_after_restart(binary, board, accounts):
    server = Server(binary, board, **accounts)
    try:
        with (
            closing(Client(server.port)) as alice,
            closing(Client(server.port)) as bob,
            closing(Client(server.port)) as admin,
        ):
            auth(alice, "alice")
            auth(bob, "bob")
            auth(admin, "admin")
            deliver_saved_draft(alice, bob)
            reply_revision = save_private_reply(admin, alice, bob)
            check_deleted_parent(alice, bob, reply_revision)
    finally:
        server.close()


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix="mail-service-") as directory:
        root = Path(directory)
        board, members, admins = root / "notes", root / "members", root / "admins"
        register_members(binary, board, members, admins)
        accounts = dict(members=members, admins=admins)
        revision = check_suspended_recipient(binary, board, accounts)

        check_disabled_mail(binary, board, accounts)

        check_lower_quota(binary, board, accounts, root, revision)

        check_delivery_after_restart(binary, board, accounts)
    print(
        "PASS mail Core integration: recipient state, persisted draft, quotas, private reply and cleanup"
    )


if __name__ == "__main__":
    run(sys.argv[1])
