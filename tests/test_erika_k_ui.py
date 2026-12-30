"""Erika-K through real Telnet connections, with optional terminal captures."""

import argparse
from contextlib import ExitStack, closing
from pathlib import Path
import re
import tempfile
import time

from test_board import Server
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize
from test_wwiv_ui import tool

MAIN, BOARD, INDEX = b"MAIN> ", b"BOARD> ", b"INDEX> "
APPEND, MORE = b"APPEND> ", b"More [Enter/Q]> "
CALL, ROOM, CHAT = b"CALL> ", b"Room> ", b"CHAT #0> "
MAIL, FILE, MODE, GAME = b"MAIL> ", b"FILE> ", b"MODE> ", b"GAME> "
OPTIONS = [
    "--ui-policy",
    "MEMBERS",
    "--ui-default",
    "erika-k",
    "--ui-allow",
    "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs,wwiv,erika-k",
]


def login(client, user, prompt=MAIN, width=None):
    gate = client.until(b"ID> ")
    if width is not None:
        resize(client, width, 24)
    client.cmd("LOGIN " + user, b"Password> ")
    out = client.cmd(PASSWORD, prompt)
    assert PASSWORD.encode() not in client.wire, out
    return gate, out


def compose(client, command, title, body, prompt):
    client.cmd(command, b"Title> ")
    client.cmd(title, b"Text> ")
    client.cmd(body, b"Text> ")
    client.cmd(".", b"Editor> ")
    assert body.encode() in client.cmd("p", b"Editor> ")
    return client.cmd("w", prompt)


def peer_id(page, user):
    match = re.search(rb"(?m)^#([0-9]+) +" + user.encode() + rb" +", page)
    assert match, page
    return str(int(match[1]))


class RawTelnet(Client):
    def __init__(self, port, user):
        super().__init__(port)
        self.until(b"ID> ")
        self.cmd("RAW", b"RAW\r\n")
        self.cmd("LOGIN " + user, b"PASSWORD\r\n")
        self.cmd(PASSWORD, ("LOGGED IN " + user + "\r\n").encode())

    def reply(self, title, body, parent):
        self.cmd(f"REPLY {parent} {title}", b"EDIT end with . or /CANCEL\r\n")
        self.send(body.encode() + b"\r\n.\r\n")
        self.until(b"SAVED ")
        return int(self.until(b"\r\n"))


def capture(client, output, language, width, user, peer):
    screens = {}
    more = "続き [Enter/Q]> ".encode() if language == "ja" else MORE
    screens["login"], screens["main"] = login(client, user, width=width)
    screens["boards"] = client.cmd("BM", BOARD)
    client.cmd("1", BOARD)
    screens["forum"] = client.cmd("SUB", b"(BJ\\1) BOARD> ")
    client.cmd("1", BOARD)
    screens["index"] = client.cmd("BX", INDEX)
    screens["append"] = client.cmd("BR 1", more)
    client.cmd("Q", BOARD)
    client.cmd("BR 1 13", APPEND)
    screens["append-input"] = client.cmd("APPEND", b"Title> ")
    client.cmd("Sample append", b"Text> ")
    client.cmd("A synthetic example", b"Text> ")
    client.cmd(".", b"Editor> ")
    screens["editor"] = client.cmd("?", b"Editor> ")
    client.cmd("q", APPEND)
    client.cmd("/", MAIN)
    screens["unread"] = client.cmd("T", INDEX)
    client.cmd("/", MAIN)
    client.cmd("ASET 2", MAIN)
    screens["tour"] = client.cmd("A", more)
    client.cmd("Q", BOARD)
    client.cmd("/", MAIN)
    screens["call"] = client.cmd("4", CALL)
    screens["connections"] = client.cmd("", CALL)
    screens["telegram"] = client.cmd(peer_id(screens["connections"], peer), b"Telegram> ")
    client.cmd("", CALL)
    screens["rooms"] = client.cmd("X", ROOM)
    screens["chat"] = client.cmd("0", CHAT)
    client.cmd("..", CALL)
    client.cmd(".", MAIN)
    screens["mail"] = client.cmd("3", MAIL)
    client.cmd("/", MAIN)
    screens["library"] = client.cmd("2", FILE)
    screens["files"] = client.cmd("FX", FILE)
    client.cmd("/", MAIN)
    screens["settings"] = client.cmd("6", MODE)
    if language == "ja":
        assert "回線一覧".encode() in screens["connections"]
        assert "環境設定".encode() in screens["main"]
    issues = []
    for screen, display in screens.items():
        lines = display.decode("utf-8").splitlines()
        overflow = [(cell_count(line), line) for line in lines if cell_count(line) > width]
        if overflow:
            issues.append((screen, language, width, overflow))
        if width == 80 and screen not in ("append", "tour"):
            if len(lines) > 24:
                issues.append((screen, language, width, f"{len(lines)} rows"))
        (output / f"erika-k-{screen}-{language}-{width}x24.txt").write_bytes(display)
    return issues


def prepare_station(root, catalog):
    banner = root / "banner.txt"
    banner.write_text("Liner Notes | Demo station\n", encoding="ascii")
    catalog.write_text(
        "1|0|all|member|General\n2|1|all|member|Shared\n"
        "3|2|all|member|Deep\n4|2|g1|g1|Secret child\n",
        encoding="ascii",
    )
    return banner


def prepare_vault(root, vaultctl, vault):
    data = root / "fixture.txt"
    data.write_bytes(b"Example file body\r\n")
    tool(vaultctl, "init", vault)
    tool(vaultctl, "import", vault, data, "fixture.txt", "A sample")
    tool(vaultctl, "board-set", vault, "-", "all", "member")


def prepare_door(root):
    game, doors = root / "game", root / "doors"
    game.write_text(
        "#!/bin/sh\nprintf 'Erika Door ready\\n'\nIFS= read -r line\n", encoding="ascii"
    )
    game.chmod(0o700)
    doors.write_text(
        f"1|0|30|{game.as_posix()}|{root.as_posix()}|Door fixture\n", encoding="ascii"
    )
    return doors


def seed_members(binary, notes, members, catalog, admins):
    with closing(Server(str(binary), notes, members=members, catalog=catalog)) as seed:
        for name in ("alice", "bob", "guestview", *(f"reader{i}" for i in range(8))):
            with closing(Raw(seed.port)) as raw:
                auth(raw, name, True)
    admins.write_text("1\n", encoding="ascii")


def open_shared_forum(alice):
    assert b"General" in alice.cmd("1", BOARD)
    alice.cmd("1", BOARD)
    assert b"Shared" in alice.cmd("SUB", b"(BJ\\1) BOARD> ")
    alice.cmd("1", BOARD)
    page = alice.cmd("SUB", b"(BJ\\2) BOARD> ")
    assert b"Deep" in page and b"Secret child" not in page, page
    alice.cmd("", b"(BJ\\1) BOARD> ")
    alice.cmd("1", BOARD)


def create_nested_replies(server, alice):
    assert b"Saved #1" in compose(alice, "BW", "Erika base", "Base from Erika", BOARD)
    with closing(RawTelnet(server.port, "bob")) as raw:
        raw.cmd("BOARD 2", b"BOARD 2 Shared")
        first = raw.reply("Reply one", "First appendix", 1)
        assert first == 2
        assert raw.reply("Nested reply", "Nested appendix", first) == 3
        for n in range(4, 14):
            assert raw.reply(f"Reply {n}", f"Appendix body {n}", 1) == n


def check_unread_and_continuation(alice):
    assert b"* #1" in alice.cmd("T", INDEX)
    display = alice.cmd("BR 1", MORE)
    assert (
        display.index(b"Base from Erika")
        < display.index(b"First appendix")
        < display.index(b"Nested appendix")
    ), display
    assert b"--- APPEND #8" in display and b"--- APPEND #9" not in display, display
    alice.cmd("Q", BOARD)
    assert b"* #1" in alice.cmd("T", INDEX), "Undisplayed appendices must remain unread"
    display = alice.cmd("BR 1 9", APPEND)
    assert b"--- APPEND #9" in display and b"--- APPEND #13" in display
    assert b"Base from Erika" not in display
    # Page continuation and an explicit start at #9 must reach the same tail.
    for advance in ("MORE", ""):
        assert b"--- APPEND #8" in alice.cmd("BR 1", MORE)
        tail = alice.cmd(advance, APPEND)
        assert b"--- APPEND #9" in tail and b"--- APPEND #13" in tail, tail
        assert b"--- APPEND #8" not in tail and b"Base from Erika" not in tail


def check_append_and_hidden_reply(server, alice):
    assert b"Saved #14" in compose(
        alice, "APPEND", "Erika response", "Reply from Erika", APPEND
    )
    with closing(RawTelnet(server.port, "alice")) as raw:
        raw.cmd("BOARD 2", b"BOARD 2 Shared")
        wire = raw.cmd("READ 14", b"END\r\n")
        assert (
            b"ARTICLE 14 PARENT 1 " in wire
            and b"TITLE Erika response\r\n" in wire
            and b"Reply from Erika" in wire
        )
        raw.cmd("HIDE 10", b"HIDDEN SAVED 10")
        raw.cmd("FILEASCII 1 ON", b"FILE ATTRIBUTE CHANGED 1")
    without_hidden = alice.cmd("BR 1 9", APPEND)
    assert (
        b"--- APPEND #10 ---" not in without_hidden
        and b"Appendix body 10" not in without_hidden
    )


def check_pager_cancellation(server, alice):
    with closing(RawTelnet(server.port, "bob")) as raw:
        raw.cmd("BOARD 2", b"BOARD 2 Shared")
        assert (
            raw.reply("Long appendix", "\r\n".join(f"Pager line {i}" for i in range(30)), 1)
            == 15
        )
    alice.cmd("MODE", MODE)
    alice.cmd("SIZE 80 12", MODE)
    alice.cmd("PAGER ON", MODE)
    alice.cmd("/", MAIN)
    partial = alice.cmd("BR 1 15", MORE)
    assert b"Pager line 0" in partial and b"Pager line 29" not in partial
    alice.cmd("Q", BOARD)
    unread = alice.cmd("T", INDEX)
    assert b"* #1" in unread, unread
    alice.cmd("MODE", MODE)
    alice.cmd("PAGER OFF", MODE)
    alice.cmd("SIZE 80 24", MODE)

    alice.cmd("/", MAIN)


def check_scan_order(alice, bob):
    assert b"Scan order saved" in alice.cmd("ASET 2", MAIN)
    assert b"#2  Shared" in alice.cmd("ASET", MAIN)
    bob.cmd("ASET 2", MAIN)
    output_scan = bob.cmd("A", MORE)
    assert b"Base from Erika" in output_scan
    bob.cmd("Q", BOARD)
    bob.cmd("/", MAIN)


def check_mail_reply_keeps_original(alice, bob):
    assert b"Mail sent" in compose(alice, "MW bob", "Erika letter", "Private note", MAIL)
    assert b"Erika letter" in bob.cmd("MX", MAIL)
    assert b"Private note" in bob.cmd("MR 1", MAIL)
    assert b"Mail sent" in compose(
        bob, "REPLY 1", "Re: Erika letter", "Private reply", MAIL
    )
    assert b"Private note" in bob.cmd("MR 1", MAIL)
    bob.cmd("/", MAIN)
    alice.cmd("/", MAIN)


def check_library_and_door(alice, door):
    assert b"File library" in alice.cmd("FM", FILE)
    assert b"fixture.txt" in alice.cmd("FX", FILE)
    assert b"fixture.txt" in alice.cmd("FIND fixture", FILE)
    text = alice.cmd("TEXT 1", FILE)
    assert b"Example file body" in text, text
    alice.cmd("/", MAIN)
    if door:
        assert b"Door fixture" in alice.cmd("LN GAMES", GAME)
        alice.cmd("1", b"Erika Door ready")
        alice.cmd("quit", GAME)
        alice.cmd("/", MAIN)


def check_telegram_preferences(alice, bob):
    bob.cmd("C", CALL)
    bob.cmd("B", CALL)
    page = alice.cmd("4", CALL)
    dest = peer_id(page, "bob")
    # A large line number must never wrap back to a displayed peer.
    for invalid in (str((1 << 32) + int(dest)), dest + " extra"):
        assert b"Line unavailable" in alice.cmd(invalid, CALL)
    alice.cmd("#" + dest, b"Telegram> ")
    assert b"Telegram delivered" in alice.cmd("Testing bell", CALL)
    assert b"Testing bell\a" in bob.until(CALL)
    alice.cmd(dest, b"Telegram> ")
    assert b"Receiving telegrams: OFF" in bob.cmd("S OFF", CALL)
    for malformed in ("S ON extra", "S other"):
        assert b"Invalid command or argument" in bob.cmd(malformed, CALL)
    assert b"Receiving telegrams: OFF" in bob.cmd("S", CALL)
    assert b"Telegram refused" in alice.cmd("Blocked payload", CALL)
    assert b"Receiving telegrams: ON" in bob.cmd("S ON", CALL)


def check_disconnected_recipient(server, alice, bob):
    with closing(Client(server.port)) as temporary:
        login(temporary, "guestview")
        target = peer_id(alice.cmd("", CALL), "guestview")
        alice.cmd(target, b"Telegram> ")
    for _ in range(10):
        if b"guestview" not in bob.cmd("", CALL):
            break
    else:
        raise AssertionError("Disconnected peer remained in the WHO list")
    assert b"Telegram not delivered" in alice.cmd("Stale target payload", CALL)


def check_chat_return(alice, bob):
    bob.cmd("X", ROOM)
    assert b"Chat room 0" in bob.cmd("0", CHAT)
    alice.cmd("X", ROOM)
    alice.cmd("0", CHAT)
    bob.until(b"joined\r\n")
    time.sleep(0.5)  # The shared Chat Core throttles sends after a telegram.
    alice.cmd("Hello room", CHAT)
    assert b"Hello room" in bob.until(CHAT)
    assert b"Telegram service" in alice.cmd("..", CALL)
    bob.cmd("..", CALL)
    alice.cmd(".", MAIN)
    bob.cmd(".", MAIN)


def check_reply_across_profiles(alice):
    alice.cmd("UI mmm", b"UI preference saved.")
    alice.until(b"MAIN>> ")
    assert b"Erika base" in alice.cmd("open -i #2", b"INDEX> ")
    alice.send(b"1")
    alice.until(b"OPEN> ")
    # Reply #14 is the twelfth visible reply after hiding #10.
    alice.send(b"1")
    alice.until(b"Response number> 1")
    related = alice.cmd("2", b"OPEN> ")
    assert b"Reply from Erika" in related, related
    alice.send(b"q")
    alice.until(b"NOTES>> ")
    alice.cmd("/", b"MAIN>> ")
    alice.cmd("UI wani-bbs", b"UI preference saved.")
    alice.until(b"/> ")
    alice.cmd("layout 2 mnotes", b"/> ")
    alice.cmd("b #2", b"/board/2> ")
    alice.cmd("1", b"/board/2 read> ")
    page = alice.cmd(".", b"/board/2 pages> ")
    if b"#14" not in page:
        page = alice.cmd("more", b"/board/2 pages> ")
    assert b"#14" in page, page
    alice.cmd("cd /", b"/> ")
    alice.cmd("UI wwiv", b"UI preference saved.")
    alice.until(b"][Shared]: ")
    alice.cmd("ST", b"Read: ")
    reply = alice.cmd("14", b"Read: ")
    assert b"Erika response" in reply and b"Reply from Erika" in reply, reply
    alice.cmd("Q", b"][Shared]: ")
    alice.cmd("UI erika-k", b"UI preference saved.")
    alice.until(MAIN)


def save_quiet_mode(alice):
    alice.cmd("MODE", MODE)
    assert b"Display settings saved" in alice.cmd("MENU QUIET", MODE)
    assert b"ERIKA-K style" not in alice.cmd("/", MAIN)


def check_settings_after_restart(start):
    with closing(start(profile="rtbbs")) as server, closing(Client(server.port)) as saved:
        saved.until()
        saved.cmd("LOGIN alice", b"> ")
        assert b"ERIKA-K style" not in saved.cmd(PASSWORD, MAIN)
        assert b"#2  Shared" in saved.cmd("ASET", MAIN)
        assert b"ERIKA-K style" in saved.cmd("GUIDE", MAIN)


def check_terminal_captures(start, output):
    output.mkdir(parents=True, exist_ok=True)
    issues = []
    for li, language in enumerate(("en", "ja")):
        with (
            closing(start(language=language)) as server,
            closing(Client(server.port)) as peer,
        ):
            login(peer, "guestview")
            for wi, width in enumerate((40, 60, 80, 120)):
                with closing(Client(server.port)) as client:
                    issues.extend(
                        capture(
                            client,
                            output,
                            language,
                            width,
                            f"reader{li * 4 + wi}",
                            "guestview",
                        )
                    )
    assert not issues, issues


def run(binary, vaultctl, output=None, door=True):
    with tempfile.TemporaryDirectory(prefix="ln-erika-") as tmp:
        root = Path(tmp)
        notes, members, catalog, admins, vault = (
            root / name for name in ("notes", "members", "catalog", "admins", "vault")
        )
        banner = prepare_station(root, catalog)
        prepare_vault(root, vaultctl, vault)
        doors = prepare_door(root)

        def start(profile="erika-k", language="en"):
            return Server(
                str(binary),
                notes,
                members=members,
                catalog=catalog,
                admins=admins,
                vault=vault,
                telnet=True,
                menu=True,
                language=language,
                options=OPTIONS
                + ["--ui-default", profile, "--doors", str(doors), "--banner", str(banner)],
            )

        seed_members(binary, notes, members, catalog, admins)

        with ExitStack() as scope:
            server = scope.enter_context(closing(start()))
            alice = scope.enter_context(closing(Client(server.port)))
            bob = scope.enter_context(closing(Client(server.port)))
            login(alice, "alice")
            login(bob, "bob")
            open_shared_forum(alice)
            create_nested_replies(server, alice)
            check_unread_and_continuation(alice)
            check_append_and_hidden_reply(server, alice)
            check_pager_cancellation(server, alice)
            check_scan_order(alice, bob)

            check_mail_reply_keeps_original(alice, bob)

            check_library_and_door(alice, door)

            check_telegram_preferences(alice, bob)
            check_disconnected_recipient(server, alice, bob)
            check_chat_return(alice, bob)
            check_reply_across_profiles(alice)
            save_quiet_mode(alice)

        check_settings_after_restart(start)

        if output:
            check_terminal_captures(start, output)
    print(
        "PASS Erika-K hierarchy, append pages, unread cancellation, scan settings, mail, files, telegram, chat and shared replies"
    )


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("runtime", type=lambda p: Path(p).resolve())
    cli.add_argument("vaultctl", type=lambda p: Path(p).resolve())
    cli.add_argument("--output", type=Path)
    cli.add_argument("--without-door", action="store_true")
    args = cli.parse_args()
    run(args.runtime, args.vaultctl, args.output, not args.without_door)
