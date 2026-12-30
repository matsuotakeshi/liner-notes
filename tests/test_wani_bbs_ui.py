"""WANI-BBS on the shared Telnet listener and SQLite store."""

from contextlib import ExitStack, closing
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from test_board import Server
from test_members import PASSWORD, auth
from test_mmm_ui import post as mmm_post
from test_runtime import Client as Raw
from test_telnet import Client

MAIN = b"/> "
BOARD = b"/board/1> "
INDEX = b"/board/1 index> "
PAGES = b"/board/1 pages> "
READ = b"/board/1 read> "
EDITOR = b"Editor> "
PROFILE = [
    "--ui-default",
    "wani-bbs",
    "--ui-policy",
    "MEMBERS",
    "--ui-allow",
    "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs",
]


def post(client, title, body, prompt, command="w"):
    client.cmd(command, b"Title> ")
    client.cmd(title, b"Text> ")
    client.cmd(body, b"Text> ")
    client.cmd(".", EDITOR)
    output = client.cmd("W", prompt)
    assert b"Saved #" in output, output


def prepare_station(binary, root, notes, members, admins, catalog):
    catalog.write_text(
        "1|0|all|member|Workshop\n2|1|g1|g1|Private\n3|0|all|member|Library\n"
        "4|1|all|member|Shared board\n"
    )
    db = ["--database-structured", str(root / "data.sqlite")]
    with closing(Server(binary, notes, members=members, catalog=catalog, options=db)) as seed:
        for name in ("alice", "bob"):
            with closing(Raw(seed.port)) as client:
                auth(client, name, True)
    admins.write_text("1\n", encoding="ascii")
    return db


def write_door_fixture(root):
    game, doors = root / "game", root / "doors"
    game.write_text("#!/bin/sh\nprintf 'TEST DOOR: %s\\n' \"$LINER_USER\"\n")
    game.chmod(0o700)
    doors.write_text(f"1|0|30|{game}|{root}|WANI fixture\n")
    return doors


def check_board_hierarchy(alice):
    board_list = alice.cmd("b", b"/board> ")
    assert b"Workshop" in board_list and b"Library" in board_list and b"Private" not in board_list
    assert b"Shared board" not in board_list, board_list
    parent = alice.cmd("1", BOARD)
    assert re.search(rb"(?m)^\s*b\s+Child boards\b", parent), parent
    children = alice.cmd("b", b"/board> ")
    assert b"#4  Shared board" in children and b"Private" not in children, children
    assert b"Shared board" in alice.cmd("1", b"/board/4> ")
    alice.cmd("cd /", MAIN)
    alice.cmd("b Workshop", BOARD)


def create_notes(alice):
    assert b"Multi-notes" in alice.cmd("?", BOARD)
    assert b"Setting saved" in alice.cmd("S", BOARD)
    assert b"#1  Workshop" in alice.cmd("subscriptions", BOARD)
    assert b"Setting saved" in alice.cmd("U", BOARD)
    assert b"Workshop" not in alice.cmd("subscriptions", BOARD)
    assert b"Setting saved" in alice.cmd("S", BOARD)
    post(alice, "cover", "cover body", BOARD)
    post(alice, "other cover", "without pages", BOARD)
    assert b"cover body" in alice.cmd("1", READ)
    post(alice, "first page", "first page body", READ, "W")


def reply_from_mmm(bob):
    bob.cmd("UI mmm", b"UI preference saved.")
    bob.until(b"MAIN>> ")
    bob.cmd("open -b1 #1", b"OPEN> ")
    bob.send(b" ")
    assert b"first page body" in bob.until(b"OPEN> ")
    bob.send(b"w")
    bob.until(b"Title> ")
    mmm_post(bob, b"nested page", b"reply to first page", b"OPEN> ")
    bob.send(b"q")
    bob.until(b"NOTES>> ")
    bob.cmd("/", b"MAIN>> ")
    bob.cmd("UI wani-bbs", b"UI preference saved.")
    bob.until(MAIN)


def check_nested_pages(alice):
    alice.cmd("1", READ)
    pages = alice.cmd(".", PAGES)
    assert re.findall(rb"Page [0-9]+  #(\d+)", pages) == [b"3", b"4"], pages
    assert b"reply to first page" in alice.cmd("2", READ)
    assert b"Personal file replaced" in alice.cmd("S", READ)
    assert b"reply to first page" in alice.cmd("type", READ)


def check_layout_and_sequencer(alice):
    alice.cmd("layout 1 flat", READ)
    alice.cmd("cd /", MAIN)
    alice.cmd("b Workshop", BOARD)
    page = alice.cmd("l", INDEX)
    assert re.findall(rb"Article #(\d+)", page) == [b"1", b"2", b"3", b"4"], page
    assert b"without pages" in alice.cmd("2", READ)
    assert b"first page body" in alice.cmd("", READ)
    assert b"without pages" in alice.cmd("B", READ)
    alice.cmd("b", b"/board> ")
    alice.cmd("cd /", MAIN)
    alice.cmd("layout 1 mnotes", MAIN)
    assert b"Sequencer:" in alice.cmd("seqset", MAIN)
    assert b"Note #1" in alice.cmd("open -f -i", INDEX)
    alice.cmd("Z", BOARD)
    alice.cmd("cd /", MAIN)

    alice.cmd("layout 1 flat", MAIN)


def check_mail_files(alice, bob):
    mailbox = b"/system/mail> "
    alice.cmd("mail bob", b"Title> ")
    alice.cmd("Mail fixture", b"Text> ")
    alice.cmd("Private fixture text", b"Text> ")
    alice.cmd(".", EDITOR)
    assert b"Mail sent" in alice.cmd("W", mailbox)
    assert b"Mail fixture" in bob.cmd("mail", mailbox)
    assert b"Private fixture text" in bob.cmd("r 1", mailbox)
    assert b"Personal file replaced" in bob.cmd("S", mailbox)
    assert b"Private fixture text" in bob.cmd("type", mailbox)
    bob.cmd("cd /", MAIN)
    alice.cmd("cd /", MAIN)


def check_permissions_and_topics(alice, bob):
    assert b"unavailable" in bob.cmd("layout 1 mnotes", MAIN)
    assert b"unavailable" in bob.cmd("b #2", MAIN)
    assert b"Topic posted" in bob.cmd("topic -w quiet message", MAIN)
    assert b"quiet message" in alice.cmd("topic", MAIN)
    assert b"No topic entries" in alice.cmd("topic", MAIN)
    assert b"quiet message" in bob.cmd("topic", MAIN)
    assert b"Topic posted" in alice.cmd("topic -w another message", MAIN)
    assert b"unavailable" in bob.cmd("topic -d 2", MAIN)
    assert b"Topic deleted" in alice.cmd("topic -d 1", MAIN)


def check_live_sessions(start, login):
    with ExitStack() as stack:
        server = stack.enter_context(closing(start()))
        alice, bob = (login(stack, server, name) for name in ("alice", "bob"))
        check_board_hierarchy(alice)
        create_notes(alice)
        reply_from_mmm(bob)
        check_nested_pages(alice)
        check_layout_and_sequencer(alice)
        check_mail_files(alice, bob)
        check_permissions_and_topics(alice, bob)
        alice.cmd("g", b"/game> ")
        assert b"TEST DOOR: alice" in alice.cmd("1", b"/game> ")


def check_restart(start, login):
    with ExitStack() as stack:
        server = stack.enter_context(closing(start()))
        alice = login(stack, server, "alice")
        assert b"another message" in alice.cmd("topic", MAIN)
        assert b"quiet message" not in alice.cmd("topic all", MAIN)
        assert b"0 / 10240" in alice.cmd("files", MAIN)
        alice.cmd("b #1", BOARD)
        assert b"Flat board" in alice.cmd("?", BOARD)
        alice.cmd("layout 1 mnotes", BOARD)
        assert b"Note #2" in alice.cmd("l", INDEX)
        assert b"without pages" in alice.cmd("2", READ)


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix="ln-wani-bbs-") as tmp:
        root = Path(tmp)
        notes, members = root / "notes", root / "members"
        catalog, admins = root / "catalog", root / "admins"
        db = prepare_station(binary, root, notes, members, admins, catalog)
        doors = write_door_fixture(root)

        def start():
            return Server(
                binary,
                notes,
                members=members,
                catalog=catalog,
                admins=admins,
                telnet=True,
                menu=True,
                language="en",
                options=db + PROFILE + ["--doors", str(doors)],
            )

        def login(stack, server, name):
            client = stack.enter_context(closing(Client(server.port)))
            client.until(b"Login> ")
            assert b"UI selection unavailable" in client.cmd("UI mmm", b"Login> ")
            client.cmd("login " + name, b"Password> ")
            assert PASSWORD.encode() not in client.cmd(PASSWORD, MAIN)
            return client

        check_live_sessions(start, login)
        check_restart(start, login)
    print(
        "PASS WANI-BBS directory, flat and multi-notes, MMM interoperability, Topic, Door and restart"
    )


def publish_traversal_articles(author):
    for board in (1, 2):
        result = author.cmd(f"layout {board} flat", MAIN)
        assert b"Setting saved" in result, result
    author.cmd("b Workshop", BOARD)
    post(author, "FirstTitle", "FirstBody", BOARD)
    post(author, "SecondTitle", "SecondBody", BOARD)
    author.cmd("cd /", MAIN)
    author.cmd("b Library", b"/board/2> ")
    post(author, "ThirdTitle", "ThirdBody", b"/board/2> ")


def check_index_aliases(reader, position, initial):
    for command in ("read", "fastread", "fast", "cont"):
        index = reader.cmd(command, INDEX)
        assert b"FirstTitle" in index and b"SecondTitle" in index, index
        assert b"Body" not in index and b"ThirdTitle" not in index, index
        reader.cmd("Z", BOARD)
        reader.cmd("cd /", MAIN)
        assert position() == initial


def check_individual_read(reader, position, initial):
    reader.cmd("fast", INDEX)
    article = reader.cmd("1", READ)
    assert b"FirstBody" in article and b"SecondBody" not in article, article
    reader.cmd("Z", BOARD)
    reader.cmd("cd /", MAIN)
    assert position() == initial
    remaining = reader.cmd("cont", INDEX)
    assert b"FirstTitle" not in remaining and b"SecondTitle" in remaining, remaining
    other = reader.cmd("q", b"/board/2 index> ")
    assert b"ThirdTitle" in other and b"ThirdBody" not in other, other
    reader.cmd("Q", b"/board> ")
    reader.cmd("cd /", MAIN)
    assert position() == initial


def check_sequence_reset(reader, position, initial):
    reader.cmd("fastread", INDEX)
    reader.cmd("z", BOARD)
    reader.cmd("cd /", MAIN)
    assert position() > initial

    # Reset the traversal window only. An individually read article stays read.
    assert b"Setting saved" in reader.cmd("seqset reset", MAIN)
    assert position() == initial
    again = reader.cmd("cont", INDEX)
    assert b"FirstTitle" not in again and b"SecondTitle" in again, again
    assert b"ThirdTitle" in reader.cmd("Q", b"/board/2 index> ")
    reader.cmd("Q", b"/board> ")
    reader.cmd("cd /", MAIN)
    assert position() > initial
    assert b"Setting saved" in reader.cmd("seqset reset", MAIN)
    after_q = reader.cmd("read", INDEX)
    assert b"FirstTitle" not in after_q and b"SecondTitle" in after_q, after_q
    reader.cmd("Z", BOARD)


def traversal(binary):
    """Check the Liner Notes index aliases separately from DOS/V streaming."""
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix="ln-wani-scan-") as tmp, ExitStack() as stack:
        root = Path(tmp)
        catalog = root / "catalog"
        catalog.write_text("1|0|all|member|Workshop\n2|0|all|member|Library\n", encoding="ascii")
        opts = dict(members=root / "members", catalog=catalog)
        db = ["--database-structured", str(root / "data.sqlite")]
        with closing(Server(binary, root / "notes", **opts, options=db)) as seed:
            for name in ("poster", "scanner"):
                with closing(Raw(seed.port)) as client:
                    auth(client, name, True)
        admins = root / "admins"
        admins.write_text("1\n", encoding="ascii")
        server = stack.enter_context(
            closing(
                Server(
                    binary,
                    root / "notes",
                    **opts,
                    admins=admins,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=db + PROFILE,
                )
            )
        )

        def login(name):
            client = stack.enter_context(closing(Client(server.port)))
            client.until(b"Login> ")
            client.cmd("login " + name, b"Password> ")
            client.cmd(PASSWORD, MAIN)
            return client

        author = login("poster")
        publish_traversal_articles(author)

        reader = login("scanner")

        def position():
            response = reader.cmd("seqset", MAIN)
            match = re.search(rb"Sequencer: (\d+)", response)
            assert match, response
            return int(match[1])

        initial = position()
        check_index_aliases(reader, position, initial)
        check_individual_read(reader, position, initial)
        check_sequence_reset(reader, position, initial)
    print("PASS WANI-BBS read aliases, individual read state and traversal checkpoints")


def vault_roundtrip(binary):
    binary = Path(binary).resolve()
    with tempfile.TemporaryDirectory(prefix="ln-wani-vault-") as tmp:
        root = Path(tmp)
        vault, payload, helper = (root / name for name in ("vault", "fixture", "transfer-helper"))
        data = b"Program fixture\n"
        payload.write_bytes(data)
        vaultctl = binary.with_name("vaultctl")
        subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
        subprocess.run(
            [vaultctl, "import", vault, payload, "WANI.TXT", "program description"],
            check=True,
            capture_output=True,
        )
        helper.write_text(
            "#!/bin/sh\nprintf 'HELPER %s %s\\n' \"$1\" \"$2\"\nprintf 'DONE OK 1 "
            + str(len(data))
            + "\\n' >&3\n"
        )
        helper.chmod(0o700)
        with closing(Server(str(binary), root / "notes", members=root / "members")) as active:
            with closing(Raw(active.port)) as raw:
                auth(raw, "reader", True)
        with closing(
            Server(
                str(binary),
                root / "notes",
                members=root / "members",
                vault=vault,
                zhelper=helper,
                telnet=True,
                menu=True,
                language="en",
                options=PROFILE,
            )
        ) as active:
            with closing(Client(active.port)) as client:
                client.until(b"Login> ")
                client.cmd("login reader", b"Password> ")
                client.cmd(PASSWORD, MAIN)
                prompt = b"/pool> "
                client.cmd("p", prompt)
                assert b"WANI.TXT" in client.cmd("l", prompt)
                assert b"program description" in client.cmd("r 1", prompt)
                assert b"WANI.TXT" in client.cmd("f *.TXT", prompt)
                assert b"HELPER send 1" in client.cmd("x 1", prompt)
    print("PASS WANI-BBS program listing, search, details and transfer helper")


if __name__ == "__main__":
    run(sys.argv[1])
    traversal(sys.argv[1])
    vault_roundtrip(sys.argv[1])
