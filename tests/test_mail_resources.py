"""Socket regression for owned attachment views and private common-buffer import."""

from contextlib import ExitStack, closing
import hashlib
from pathlib import Path
import sys
import tempfile

from test_board import Server, read as article_read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_mail import listing, read
from test_stage58 import cmd
from chat_fixture import command

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / "scripts"))
from transfer_connectors import MailConnector, RemoteError


def files(client):
    rows, cursor = [], 0
    for _ in range(8):
        # The Core accepts an initial zero cursor, but the text command's
        # explicit number argument must be positive. Omit it on the first page.
        request = f"MAIL FILES {cursor}" if cursor else "MAIL FILES"
        client.send((request + "\n").encode())
        header = client.line()
        assert header == b"MAIL FILES", (request, header)
        while True:
            line = client.line()
            if line.startswith(b"END MAILFILES NEXT "):
                next_cursor = int(line.split()[-1])
                break
            assert line.startswith(b"MAILFILE "), line
            rows.append(line)
        if not next_cursor:
            return rows
        assert next_cursor > cursor
        cursor = next_cursor
    raise AssertionError("attachment page cursor did not terminate")


def imported(client, expected):
    assert cmd(client, "MAIL EXIT") == b"MAIL CLOSED"
    assert cmd(client, "POST imported").startswith(b"EDIT")
    assert cmd(client, "/BUFFER") == b"BUFFER IMPORTED"
    saved = cmd(client, ".")
    assert saved.startswith(b"SAVED "), saved
    assert article_read(client, int(saved.split()[1]))[2] == expected


def register_members(server, admins):
    with closing(server()) as instance, ExitStack() as stack:
        for name in ("alice", "bob", "carol"):
            client = stack.enter_context(closing(Client(instance.port)))
            auth(client, name, True)
    admins.write_text("3\n", encoding="utf-8")


def open_mail_clients(instance, stack):
    alice, bob, carol = [stack.enter_context(closing(Client(instance.port))) for _ in range(3)]
    for client, name in ((alice, "alice"), (bob, "bob"), (carol, "carol")):
        auth(client, name)
    return alice, bob, carol


def open_attachments(instance, stack):
    alice_files, bob_files, carol_files = [
        stack.enter_context(closing(MailConnector("127.0.0.1", instance.port, name, PASSWORD)))
        for name in ("alice", "bob", "carol")
    ]
    return alice_files, bob_files, carol_files


def prepare_attachments(payload, digest, alice_files, bob_files, alice):
    def upload(connector, name):
        ident = connector.begin(len(payload), digest, name, "private")
        connector.write(ident, 0, payload)
        connector.finish(ident)
        return ident

    owned = []
    for i in range(10):
        owned.append(upload(alice_files, f"alice-{i}.bin"))
        if i == 1:
            other = upload(bob_files, "bob-only.bin")
    active = alice_files.begin(len(payload), digest, "unfinished.bin", "")
    cancelled = alice_files.begin(len(payload), digest, "cancelled.bin", "")
    command(alice, f"MAIL DROP {cancelled} CONFIRM", b"MAIL ATTACHMENT REMOVED")
    return owned, active, other


def check_file_owners(alice, bob, carol, owned, active, other):
    rows = files(alice)
    assert [int(row.split()[1]) for row in rows] == owned + [active], rows
    assert rows[-1].endswith(b"STATE ACTIVE NAME -")
    assert all(b"STATE READY NAME alice-" in row for row in rows[:-1])
    assert [int(row.split()[1]) for row in files(bob)] == [other]
    assert files(carol) == []


def send_saved_draft(alice, owned, body):
    command(alice, "MAIL SEND bob private", b"MAIL EDIT ")
    for ident in owned[:2]:
        command(alice, f"/ATTACH {ident}", b"MAIL ATTACHMENT ")
    alice.send(body.replace("\r\n", "\n").encode())
    command(alice, "/SAVE", b"MAIL DRAFT SAVED")
    alice.send(b"MAIL RESUME\n")
    for ident in owned[:2]:
        assert alice.line().startswith(f"MAIL ATTACHMENT {ident} SIZE ".encode())
    assert alice.line().startswith(b"MAIL DRAFT ")
    command(alice, ".", b"MAIL SENT 1")


def check_buffer_import(bob, carol, body):
    assert b"UNREAD 1" in listing(bob)[0]
    assert cmd(bob, "MAIL GET 1") == b"MAIL IMPORTED TO BUFFER"
    assert b"UNREAD 1" in listing(bob)[0]
    assert cmd(carol, "MAIL GET 1") == b"MAIL ERROR unavailable"
    imported(bob, body)


def check_attachment_access(bob_files, carol_files, owned, payload, digest, bob, other):
    assert bob_files.info(owned[0]) == (len(payload), digest)
    assert [int(row.split()[1]) for row in files(bob)] == [other]
    try:
        carol_files.info(owned[0])
    except RemoteError:
        pass
    else:
        raise AssertionError("administrator read private attachment")


def check_received_contents(bob, owned, body):
    contents = read(bob, 1)
    for ident in owned[:2]:
        assert f"MAIL ATTACHMENT {ident} SIZE ".encode() in contents
    assert body.strip().splitlines()[0].encode() in contents


def check_message_delivery(server, payload, digest, body):
    with closing(server()) as instance, ExitStack() as stack:
        alice, bob, carol = open_mail_clients(instance, stack)
        alice_files, bob_files, carol_files = open_attachments(instance, stack)

        owned, active, other = prepare_attachments(payload, digest, alice_files, bob_files, alice)
        check_file_owners(alice, bob, carol, owned, active, other)
        send_saved_draft(alice, owned, body)
        check_buffer_import(bob, carol, body)
        check_attachment_access(bob_files, carol_files, owned, payload, digest, bob, other)
        check_received_contents(bob, owned, body)
    return owned, active, other


def check_mail_deletion(server, owned, active, other, body):
    with closing(server()) as instance, ExitStack() as stack:
        alice, bob, carol = open_mail_clients(instance, stack)
        assert [int(row.split()[1]) for row in files(alice)] == owned + [active]
        assert files(carol) == []
        # Persisted buffer can still be used after restart without re-reading mail.
        command(bob, "MAIL", b"MAIL LIST")
        while not bob.line().startswith(b"MAIL END NEXT "):
            pass
        imported(bob, body)
        command(bob, "MAIL DELETE 1", b"MAIL DELETE CONFIRM")
        command(bob, "Y", b"MAIL DELETED 1")
        assert cmd(bob, "MAIL GET 1") == b"MAIL ERROR unavailable"
        assert not any(
            f"MAILFILE {ident} ".encode() in row for row in files(alice) for ident in owned[:2]
        )
        # Only the two unreferenced message attachments should disappear.
        remaining = owned[2:] + [active]
        assert [int(row.split()[1]) for row in files(alice)] == remaining
        assert [int(row.split()[1]) for row in files(bob)] == [other]
    return remaining


def check_reclaimed_files(server, remaining, other):
    with closing(server()) as instance, ExitStack() as stack:
        alice, bob = [stack.enter_context(closing(Client(instance.port))) for _ in range(2)]
        auth(alice, "alice")
        auth(bob, "bob")
        # The private store opens lazily and repeats reclamation after replay.
        assert [int(row.split()[1]) for row in files(alice)] == remaining
        assert [int(row.split()[1]) for row in files(bob)] == [other]


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix="mail-resources-") as folder:
        root = Path(folder)
        admins = root / "admins"
        options = ["--disable", "vault", "--database", str(root / "liner.sqlite")]

        def server():
            return Server(
                binary,
                root / "notes",
                members=root / "members",
                admins=admins if admins.exists() else None,
                options=options,
            )

        register_members(server, admins)
        payload = b"private blob"
        digest = hashlib.sha256(payload).hexdigest()
        body = "Private mixed case\r\nSecond line\r\n"
        owned, active, other = check_message_delivery(server, payload, digest, body)
        remaining = check_mail_deletion(server, owned, active, other, body)
        check_reclaimed_files(server, remaining, other)
    print(
        "PASS attachment owner pagination, recipient/admin ACL, draft/read metadata, buffer import and restart"
    )


if __name__ == "__main__":
    run(sys.argv[1])
