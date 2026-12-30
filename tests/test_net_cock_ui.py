"""Real Telnet clients share flat and HyperNotes views through the board worker."""

from contextlib import ExitStack, closing
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

from test_board import Server
from test_members import PASSWORD, auth
from test_mmm_ui import post as mmm_post
from test_runtime import Client as Raw
from test_telnet import Client

MENU = b"Menu> "
COMMAND = b"> "
READ = b"Read> "
WRITE = b"Write (Y/N/T/E/C/Q)> "
PROFILE = [
    "--ui-default",
    "net-cock",
    "--ui-policy",
    "MEMBERS",
    "--ui-allow",
    "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock",
]


def post(client, command, title, body, prompt=READ, confirmation="Y"):
    client.cmd(command, b"Title> ")
    client.cmd(title, b"Text> ")
    client.cmd(body, b"Text> ")
    client.cmd(".", WRITE)
    return client.cmd(confirmation, prompt)


def switch(client, profile, prompt):
    client.cmd("UI " + profile, b"UI preference saved.")
    client.until(prompt)


def ids(page):
    return [int(n) for n in re.findall(rb"(?m)^#([0-9]+)  ", page)]


def login(stack, server, user, prompt=MENU, expected=None):
    client = stack.enter_context(closing(Client(server.port)))
    client.until(b"ID> ")
    client.cmd("LOGIN " + user, b"Password> ")
    response = client.cmd(PASSWORD, prompt)
    assert PASSWORD.encode() not in response and (
        expected is None or expected in response
    ), response
    return client


def import_legacy_file(root, vaultctl, dbconvert, db):
    vault, payload = root / "vault", root / "payload"
    payload.write_bytes(b"File body\n")
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    subprocess.run(
        [vaultctl, "import", vault, payload, "DEMO.TXT", "PDS example"],
        check=True,
        capture_output=True,
    )
    legacy = root / "legacy"
    (legacy / "vault").mkdir(parents=True)
    (vault / "index.dat").rename(legacy / "vault" / "index.dat")
    subprocess.run([dbconvert, db[1], legacy], input="vault/index.dat\n", text=True, check=True)
    return vault


def seed_members(binary, notes, members, catalog, admins, db):
    with closing(Server(binary, notes, members=members, catalog=catalog, options=db)) as seed:
        for user in ("alice", "bob"):
            with closing(Raw(seed.port)) as raw:
                auth(raw, user, True)
    admins.write_text("1\n", encoding="ascii")


def prepare_door(root):
    game, doors = root / "game", root / "doors"
    game.write_text("#!/bin/sh\nprintf 'NET-COCK door: %s\\n' \"$LINER_USER\"\n")
    game.chmod(0o700)
    doors.write_text(f"1|0|30|{game}|{root}|Door fixture\n")
    return doors


def select_board_and_check_child_visibility(alice):
    board_options = alice.cmd("2", MENU)
    assert re.search(rb"(?m)^1\. +BREAD\b", board_options), board_options
    assert b"1/A  #1  Free" in alice.cmd("1", b"Board> ")
    group = alice.cmd("A", b"Board> ")
    assert b"#2  Lab" in group and b"GROUP N" in group, group
    children = alice.cmd("GROUP 1", b"Board> ")
    assert b"#4  Shared board" in children and b"Private child" not in children, children
    assert b"#2  Lab" in alice.cmd("0", b"Board> ")
    alice.cmd("0", b"Board> ")
    alice.cmd("1", READ)


def check_flat_reading_and_reply_targets(alice):
    assert b"Saved #1" in post(alice, "W", "One", "Body one")
    assert b"Saved #2" in post(alice, "W", "Two", "Body two")
    assert ids(alice.cmd("A", READ)) == [1, 2]
    assert b"One" in alice.cmd("1", READ)
    displayed = alice.cmd("R", READ)
    assert b"Body one" in displayed and b"Two" in displayed and b"Body two" not in displayed
    assert b"Saved #3" in post(alice, "P", "Reply to two", "Parent two")
    assert b"Saved #4" in post(alice, "F", "Reply to one", "Parent one")
    assert b"Reply to #2" in alice.cmd("3", READ)
    assert b"Two" in alice.cmd("U", READ)
    assert b"Reply to two" in alice.cmd("I", READ)


def check_shared_replies_and_subscriptions(alice, bob):
    switch(bob, "mash", b"MAIN>> ")
    bob.cmd("open -b2 #1", b"OPEN> ")
    bob.send(b" ")
    assert b"Parent two" in bob.until(b"OPEN> ")
    bob.send(b"w")
    bob.until(b"Title> ")
    mmm_post(bob, b"MASH nested", b"Parent three", b"OPEN> ")
    bob.send(b"q")
    bob.until(b"NOTES>> ")
    bob.cmd("/", b"MAIN>> ")
    switch(bob, "mmm", b"MAIN>> ")
    bob.cmd("open -b1 #1", b"OPEN> ")
    bob.send(b" ")
    assert b"Parent one" in bob.until(b"OPEN> ")
    bob.send(b"q")
    bob.until(b"NOTES>> ")
    bob.cmd("/", b"MAIN>> ")
    switch(bob, "wani-bbs", b"/> ")
    bob.cmd("b #1", b"/board/1> ")
    for _ in range(2):
        assert b"Setting saved" in bob.cmd("S", b"/board/1> ")
    assert bob.cmd("subscriptions", b"/board/1> ").count(b"#1  Free") == 1
    bob.cmd("2", b"/board/1 read> ")
    assert b"Page 2  #5" in bob.cmd(".", b"/board/1 pages> ")
    bob.cmd("cd /", b"/> ")
    switch(bob, "big-model", b"BIG> ")
    bob.cmd("B", b"SIG> ")
    bob.cmd("1", b"BOARD> ")
    assert b"MASH nested" in bob.cmd("R", b"LIST> ")
    bob.cmd("/", b"BIG> ")
    switch(bob, "net-cock", MENU)
    assert b"#1  Free" not in bob.cmd("BSET LIST", MENU)
    bob.cmd("BSET 2 Y", MENU)
    assert b"#2  Lab" in bob.cmd("BSET LIST", MENU)
    assert b"MASH nested" in alice.cmd("5", READ)
    assert b"Reply to two" in alice.cmd("U", READ)
    assert b"MASH nested" in alice.cmd("I", READ)
    assert ids(alice.cmd("A", READ)) == [1, 2, 3, 4, 5]


def check_command_mode_and_scan(alice):
    alice.cmd("Q", MENU)
    assert b"Mode saved" in alice.cmd("MODE COMMAND", COMMAND)
    for _ in range(2):
        alice.cmd("BSET 1 Y", COMMAND)
    saved = alice.cmd("BSET LIST", COMMAND)
    assert saved.count(b"#1  Free") == 1 and b"#2  Lab" not in saved, saved
    alice.cmd("PMOVE T", COMMAND)
    assert b"Body one" in alice.cmd("RALL", READ)
    alice.cmd("Q", COMMAND)
    stream = alice.cmd("RNALL N", COMMAND)
    assert b"Body one" in stream and b"Parent three" in stream


def check_mail_navigation(alice, bob):
    for title, body in (
        ("Private mail", "Private body"),
        ("Second mail", "Second body"),
    ):
        alice.cmd("MWRITE bob", b"Title> ")
        alice.cmd(title, b"Text> ")
        alice.cmd(body, b"Text> ")
        alice.cmd(".", WRITE)
        assert b"Mail sent" in alice.cmd("Y", b"Mail> ")
        alice.cmd("Q", COMMAND)
    inbox = bob.cmd("MREAD", b"Mail> ")
    assert b"Private mail" in inbox and b"Second mail" in inbox, inbox
    # A mail-arrival notice can redraw the prompt. Wait for the
    # response header before treating the next prompt as completion.
    for command, number, expected in (
        ("T", 1, b"Private body"),
        ("N", 2, b"Second body"),
        ("B", 1, b"Private body"),
        ("E", 2, b"Second body"),
    ):
        response = bob.cmd(command, f"Mail #{number} ".encode()) + bob.until(b"Mail> ")
        assert expected in response, response
    bob.cmd("Q", MENU)


def check_pds_batch(alice):
    alice.cmd("PDS", b"PDS> ")
    assert b"DEMO.TXT" in alice.cmd("1", b"PDS> ")
    assert b"File selected" in alice.cmd("S", b"PDS> ")
    batch = alice.cmd("BATCH L", b"Batch> ")
    assert b"#1  pending" in batch and b"list is empty" not in batch, batch
    alice.cmd("D 1", b"Batch> ")
    assert b"Batch list is empty." in alice.cmd("L", b"Batch> ")
    alice.cmd("N", b"PDS> ")
    alice.cmd("Q", COMMAND)


def check_door_and_topic(alice, bob):
    alice.cmd("GAMES", b"Game> ")
    assert b"NET-COCK door: alice" in alice.cmd("1", b"Game> ")
    alice.cmd("0", COMMAND)
    assert b"Topic posted" in alice.cmd("TOPIC -W Shared topic", COMMAND)
    assert b"Shared topic" in bob.cmd("TOPIC", MENU)


def check_draft_recovery(alice):
    alice.cmd("B #1", READ)
    assert b"Draft saved" in post(alice, "W", "Saved title", "Saved body", confirmation="Q")
    alice.cmd("DRAFT", WRITE)
    assert b"Saved body" in alice.cmd("C", WRITE)
    assert b"Saved #6" in alice.cmd("Y", READ)


def check_hidden_thread(server, alice):
    with closing(Client(server.port)) as raw:
        raw.until(b"ID> ")
        raw.cmd("RAW", b"\r\nRAW\r\n")
        raw.cmd("LOGIN alice", b"PASSWORD")
        raw.cmd(PASSWORD, b"LOGGED IN alice")
        raw.cmd("HIDE 2", b"HIDDEN SAVED")
    listed = alice.cmd("A", READ)
    assert ids(listed) == [1, 4, 6] and b"Parent two" not in listed
    assert b"unavailable" in alice.cmd("5", READ)


def check_subscriptions_after_restart(start):
    with ExitStack() as stack:
        server = stack.enter_context(closing(start()))
        alice = login(stack, server, "alice", COMMAND)
        assert b"#1  Free" in alice.cmd("BSET LIST", COMMAND)
        assert b"No more new messages" in alice.cmd("RNALL", COMMAND)
        bob = login(stack, server, "bob")
        saved = bob.cmd("BSET LIST", MENU)
        assert b"#2  Lab" in saved and b"#1  Free" not in saved, saved
        bob.cmd("BSET 2 N", MENU)
        assert b"#2  Lab" not in bob.cmd("BSET LIST", MENU)
        switch(bob, "wani-bbs", b"/> ")
        bob.cmd("b #1", b"/board/1> ")
        saved = bob.cmd("subscriptions", b"/board/1> ")
        assert b"#1  Free" in saved and b"#2  Lab" not in saved, saved
        bob.cmd("cd /", b"/> ")
        switch(bob, "net-cock", MENU)
    print("PASS: WANI and NET-COCK subscriptions remain independent across members and restart")


def prepare_local_resources(root):
    local = root / "display-local"
    localized = local / "ui" / "net-cock" / "en" / "menus"
    localized.mkdir(parents=True)
    for screen, prompt in (
        ("editor-confirm-prompt", "Choose action> "),
        ("write-preview-heading", "Subject: ${ITEM_TITLE}\n"),
        ("article-title", "Rename subject> "),
        ("editor-prompt", "Change body> "),
        ("file-batch-prompt", "Queue> "),
    ):
        (localized / (screen + ".txt")).write_text(prompt, encoding="utf-8")
    notices = localized.parent / "notices"
    notices.mkdir()
    for name, text in (
        ("login-detail", "Session fixture for ${USER_NAME}: ${CURRENT_LOGIN}"),
        ("transfer-complete", "Confirmed fixture ${TRANSFER_NUMBER} ${TRANSFER_BYTES}"),
        ("transfer-failed", "Failed receipt fixture"),
    ):
        (notices / (name + ".txt")).write_text(text + "\n", encoding="utf-8")
    helper = root / "transfer-helper"
    helper.write_text('#!/bin/sh\nprintf "DONE OK 1 12\\n" >&3\n', encoding="utf-8")
    helper.chmod(0o700)
    lists = localized.parent / "lists"
    lists.mkdir()
    (lists / "batch-status-row.txt").write_text(
        "Queue item ${ITEM_ID}: @IF ROW_TRANSFER_DONE@sent@ELSE@waiting@ENDIF@\n",
        encoding="utf-8",
    )
    defaults = Path(__file__).resolve().parents[1] / "resources" / "default"
    return local, helper, defaults


def check_extension_visibility(alice, bob):
    assert b"ADMIN " in alice.cmd("EXCOM", COMMAND)
    extension_menu = bob.cmd("EXCOM", MENU)
    assert b"FIND " in extension_menu and b"ADMIN " not in extension_menu, extension_menu


def check_custom_editor(alice):
    alice.cmd("B #1", READ)
    alice.cmd("W", b"Title> ")
    alice.cmd("Original", b"Text> ")
    alice.cmd("Literal ${ITEM_ID}", b"Text> ")
    alice.cmd(".", b"Choose action> ")
    alice.cmd("T", b"Rename subject> ")
    alice.cmd("New subject", b"Choose action> ")
    alice.cmd("E", b"Change body> ")
    alice.cmd("w", b"Choose action> ")
    preview = alice.cmd("C", b"Choose action> ")
    assert b"Subject: New subject\r\n" in preview and b"Literal ${ITEM_ID}" in preview, (
        preview
    )
    alice.cmd("N", READ)
    alice.cmd("Q", COMMAND)


def check_custom_batch_and_receipts(alice, helper):
    alice.cmd("PDS", b"PDS> ")
    alice.cmd("1", b"PDS> ")
    alice.cmd("S", b"PDS> ")
    assert b"Queue item 1: waiting" in alice.cmd("BATCH L", b"Queue> ")
    alice.cmd("N", b"PDS> ")
    if os.name == "posix":
        success = alice.cmd("Z 1", b"PDS> ")
        assert b"Confirmed fixture 1 12" in success, success
        helper.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8")
        failure = alice.cmd("Z 1", b"PDS> ")
        assert (
            b"Failed receipt fixture" in failure and b"Confirmed fixture" not in failure
        ), failure


def run(binary, vaultctl, dbconvert):
    binary, vaultctl, dbconvert = (str(Path(p).resolve()) for p in (binary, vaultctl, dbconvert))
    with tempfile.TemporaryDirectory(prefix="ln-net-cock-") as tmp:
        root = Path(tmp)
        notes, members, catalog, admins = (
            root / name for name in ("notes", "members", "catalog", "admins")
        )
        catalog.write_text(
            "1|0|all|member|Free\n2|1|all|member|Lab\n3|1|g1|g1|Restricted\n"
            "4|2|all|member|Shared board\n5|2|g1|g1|Private child\n",
            encoding="utf8",
        )
        db = ["--database-structured", str(root / "state.sqlite")]
        vault = import_legacy_file(root, vaultctl, dbconvert, db)

        def start(*display_options, zhelper=None):
            return Server(
                binary,
                notes,
                members=members,
                catalog=catalog,
                admins=admins,
                vault=vault,
                zhelper=zhelper,
                telnet=True,
                menu=True,
                language="en",
                options=db + PROFILE + ["--doors", str(doors), *display_options],
            )

        seed_members(binary, notes, members, catalog, admins, db)
        doors = prepare_door(root)

        with ExitStack() as stack:
            server = stack.enter_context(closing(start()))
            alice, bob = (login(stack, server, user) for user in ("alice", "bob"))
            select_board_and_check_child_visibility(alice)
            check_flat_reading_and_reply_targets(alice)

            check_shared_replies_and_subscriptions(alice, bob)

            check_command_mode_and_scan(alice)

            check_mail_navigation(alice, bob)

            check_pds_batch(alice)
            check_door_and_topic(alice, bob)

            check_draft_recovery(alice)

            check_hidden_thread(server, alice)

        check_subscriptions_after_restart(start)
        local, helper, defaults = prepare_local_resources(root)
        with ExitStack() as stack:
            server = stack.enter_context(
                closing(
                    start(
                        "--display-dir",
                        str(defaults),
                        "--display-local-dir",
                        str(local),
                        zhelper=helper if os.name == "posix" else None,
                    )
                )
            )
            alice = login(stack, server, "alice", COMMAND, b"Session fixture for alice:")
            bob = login(stack, server, "bob")
            check_extension_visibility(alice, bob)
            check_custom_editor(alice)
            check_custom_batch_and_receipts(alice, helper)
    print(
        "PASS NET-COCK through Telnet: menus, flat/HyperNotes, P/F, U/I, Topic, Mail, PDS, Door and settings persistence"
    )


if __name__ == "__main__":
    run(*sys.argv[1:])
