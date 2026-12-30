"""Loopback WWIV acceptance and optional capture from the same real terminal flow."""

import argparse
from contextlib import ExitStack, closing
import os
from pathlib import Path
import re
import subprocess
import tempfile

from test_board import Server, post as raw_post, read
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_stage58 import cmd
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize

GATE = b"WWIV Login: "
MAIN = b"[1][General]: "
CHILD = b"[3][Shared child]: "
PDS = b"(0)-(/): "
READ = b"Read: "
NEWS = b"New messages: "
MAIL = b"Mail: "
SENT = b"Sent mail: "
EDITOR = b"Edit (? /HELP)> "
SETUP = b"TERM>> "
BATCH = b"Batch: "

OPTIONS = [
    "--ui-policy",
    "MEMBERS",
    "--ui-default",
    "wwiv",
    "--ui-allow",
    "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs,wwiv",
]


def login(client, name, prompt=MAIN):
    client.until(GATE)
    client.cmd("LOGIN " + name, b"Password> ")
    assert PASSWORD.encode() not in client.cmd(PASSWORD, prompt)


def compose(client, command, title, body, result_prompt):
    client.cmd(command, b"Title> ")
    client.cmd(title, b"> ")
    client.cmd(body, b"> ")
    client.cmd("/EX", EDITOR)
    assert body.encode() in client.cmd("/LI", EDITOR)
    return client.cmd("/ES", result_prompt)


def tool(binary, *args):
    subprocess.run([str(binary), *map(str, args)], check=True, capture_output=True)


def capture(client, output, language, width):
    # The test client negotiates NAWS. Use the same fixtures and commands in
    # both languages; trim echoed command lines only, rather than editing output.
    newline_title = ("WWIV / Liner Notes  [BBS]").encode()
    screens = {}
    resize(client, width, 24)
    screens["bbs"] = client.cmd("?", MAIN)
    assert newline_title in screens["bbs"]
    screens["boards"] = client.cmd("*", MAIN)
    screens["titles"] = client.cmd("ST", READ)
    client.cmd("Q", MAIN)
    screens["news"] = client.cmd("N", NEWS)
    client.cmd("Q", MAIN)
    client.cmd("ST", READ)
    screens["read"] = client.cmd("1", READ)
    client.cmd("Q", MAIN)
    screens["mail"] = client.cmd("M", MAIL)
    client.cmd("Q", MAIN)
    client.cmd("P", b"Title> ")
    client.cmd("Sample post", b"> ")
    client.cmd("Example line", b"> ")
    editor = EDITOR if language == "en" else "編集 (? /HELP)> ".encode()
    screens["editor"] = client.cmd("/EX", editor)
    client.cmd("/ABT", MAIN)
    screens["pds"] = client.cmd("T", PDS)
    screens["dirs"] = client.cmd("*", PDS)
    screens["files"] = client.cmd("L", PDS)
    if b"Download" in screens["pds"] or "ダウンロード".encode() in screens["pds"]:
        screens["protocol"] = client.cmd(
            "D 1", b"Protocol (or Q)> " if language == "en" else "転送方式 (Qで戻る)> ".encode()
        )
        client.cmd("Q", PDS)
    screens["batch"] = client.cmd("X", BATCH)
    client.cmd("Q", PDS)
    client.cmd("Q", MAIN)
    screens["settings"] = client.cmd("D", SETUP)
    client.cmd("Q", MAIN)
    screens["games"] = client.cmd(".", b"GAMES>> ")
    client.cmd("Q", MAIN)
    for screen, raw in screens.items():
        text = raw.decode("utf-8")
        assert PASSWORD not in text
        assert max(map(cell_count, text.splitlines())) <= width, (screen, width, text)
        if width == 80:
            assert len(text.splitlines()) <= 24, (screen, text)
        (output / f"wwiv-{screen}-{language}-{width}x24.txt").write_bytes(raw)


def seed_boards_and_files(catalog, root, vaultctl, vault):
    catalog.write_text(
        "1|0|all|member|General\n2|0|g1|g1|Private\n"
        "3|1|all|member|Shared child\n4|3|all|member|Grandchild\n"
        "5|3|g1|g1|Hidden child\n",
        encoding="ascii",
    )
    archive = root / "payload"
    archive.write_bytes(b"WWIV file body\r\n")
    tool(vaultctl, "init", vault)
    tool(vaultctl, "import", vault, archive, "tools.bin", "Utilities bundle")
    tool(vaultctl, "import", vault, archive, "readme.txt", "Plain documentation")
    tool(vaultctl, "board-set", vault, "-", "all", "member")
    tool(vaultctl, "board-set", vault, "UTILITY", "all", "member")
    tool(vaultctl, "import-in", vault, "UTILITY", archive, "commands.txt", "Command reference")


def configure_door(root, loopback):
    game, doors = root / "game", root / "doors"
    game.write_bytes(
        b"#!/bin/sh\nprintf 'WWIV game ready\\n'\nIFS= read -r line\nprintf 'WWIV game exit\\n'\n"
    )
    game.chmod(0o700)
    game_path, cwd = game.as_posix(), root.as_posix()
    if os.name == "nt" and loopback:
        game_path = "/" + game_path[0].lower() + game_path[2:]
        cwd = "/" + cwd[0].lower() + cwd[2:]
    doors.write_text(f"1|0|30|{game_path}|{cwd}|Door fixture\n", encoding="ascii")
    options = OPTIONS + ["--doors", str(doors)]
    if loopback:
        options += ["--bind", "127.0.0.1"]
    return options


def seed_members_and_articles(binary, notes, members, catalog, admins):
    with closing(Server(str(binary), notes, members=members, catalog=catalog)) as seed:
        for name in ("alice", "bob", *(f"reader{i}" for i in range(8))):
            with closing(Raw(seed.port)) as raw:
                auth(raw, name, True)
        with closing(Raw(seed.port)) as raw:
            auth(raw, "alice")
            assert raw_post(raw, "General title", "General body") == 1
            assert cmd(raw, "BOARD 3").startswith(b"BOARD 3 ")
            assert raw_post(raw, "Child first", "Child body") == 2
            assert raw_post(raw, "Second title", "Second body") == 3
    admins.write_text("1\n", encoding="ascii")


def select_shared_child(alice, bob):
    boards = alice.cmd("*", MAIN)
    assert b"Shared child" in boards and b"Grandchild" in boards
    assert b"Private" not in boards and b"Hidden child" not in boards
    assert b"unavailable" in bob.cmd("2", MAIN)
    alice.cmd("3", CHILD)


def check_pds_search(alice):
    assert b"Child title" not in alice.cmd("T", PDS)
    assert b"tools.bin" in alice.cmd("L", PDS)
    names = alice.cmd("S Tools", PDS)
    assert b"tools.bin" in names and b"readme.txt" not in names
    descriptions = alice.cmd("F Utilities", PDS)
    assert b"tools.bin" in descriptions and b"readme.txt" not in descriptions
    assert b"No matching files" in alice.cmd("S Utilities", PDS)
    assert b"New-file date saved" in alice.cmd("P 2000-01-01", PDS)
    assert b"readme.txt" in alice.cmd("N", PDS)


def select_utility_directory(alice):
    directory = alice.cmd("*", PDS)
    row = re.search(rb"(?m)^ *(\d+) : UTILITY", directory)
    assert row, directory
    selected = b"(" + row[1] + b")-(UTILITY): "
    alice.cmd(row[1], selected)
    assert b"commands.txt" in alice.cmd("L", selected)
    for query in ("S txt", "F reference", "N"):
        matches = alice.cmd(query, selected)
        assert b"commands.txt" in matches and b"readme.txt" not in matches, matches
    alice.cmd("Q", CHILD)
    alice.cmd("T", selected)
    return selected


def check_batch_selection(alice, selected):
    alice.cmd("X", BATCH)
    assert b"File selected" in alice.cmd("A 1", BATCH)
    assert b"1 selected, 16 bytes" in alice.cmd("L", BATCH)
    assert b"File selected" in alice.cmd("A 1", BATCH)
    alice.cmd("D 999", BATCH)
    assert b"1 selected, 16 bytes" in alice.cmd("L", BATCH)
    alice.cmd("D 1", BATCH)
    assert b"0 selected" in alice.cmd("L", BATCH)
    alice.cmd("Q", selected)
    alice.cmd("Q", CHILD)


def check_reply_and_scan_settings(alice):
    titles = alice.cmd("st", READ)
    assert re.findall(rb"(?m)^\s+(\d+) \*\+", titles) == [b"2", b"3"], titles
    assert b"Child body" in alice.cmd("2", READ)
    assert b"Saved #4" in compose(alice, "REPLY", "Reply title", "Reply body", READ)
    assert b"Mail sent" in compose(alice, "A", "Author reply", "Private reply", READ)
    alice.cmd("Q", CHILD)
    assert b"Displaying" not in alice.cmd("D", SETUP)
    assert b"News boards saved" in alice.cmd("SCANSET SET 3", SETUP)
    alice.cmd("Q", CHILD)


def check_news_resume(bob):
    assert b"General body" in bob.cmd("Q", NEWS)
    assert b"No more messages" in bob.cmd("", MAIN)
    bob.cmd("3", CHILD)
    assert b"Child body" in bob.cmd("Q", NEWS)
    bob.cmd("Q", CHILD)
    assert b"Second body" in bob.cmd("N", NEWS)
    bob.cmd("Q", CHILD)
    assert b"Reply body" in bob.cmd("N", NEWS)
    bob.cmd("Q", CHILD)
    bob.cmd("3", CHILD)
    assert b"New-message scan finished" in bob.cmd("N", CHILD)


def check_reply_keeps_mail(alice):
    alice.cmd("M", MAIL)
    assert b"Private reply" in alice.cmd("I", b"Mail: D,I,R,A,? : ")
    assert b"Mail sent" in compose(
        alice, "A", "Keep original", "Followup", b"Mail: D,I,R,A,? : "
    )
    alice.send(b"R\r\n")
    alice.until(b"Private reply")
    alice.until(b"Mail: D,I,R,A,? : ")
    alice.cmd("Q", CHILD)


def check_door_return(alice):
    assert b"Door fixture" in alice.cmd(".", b"GAMES>> ")
    alice.cmd("1", b"WWIV game ready")
    alice.cmd("quit", b"GAMES>> ")
    alice.cmd("Q", CHILD)


def check_quiet_help(alice):
    assert b"Menus hidden" in alice.cmd("X", CHILD)
    assert b"WWIV / Liner Notes" in alice.cmd("?", CHILD)


def return_to_wwiv(client):
    client.cmd("UI wwiv", b"UI preference saved.")
    client.until(CHILD)


def check_mmm_reply(alice):
    alice.cmd("UI mmm", b"UI preference saved.")
    alice.until(b"MAIN>> ")
    assert b"Child first" in alice.cmd("open -i #3", b"INDEX> ")
    alice.send(b"1")
    assert b"Child body" in alice.until(b"OPEN> ")
    alice.send(b" ")
    assert b"Reply body" in alice.until(b"OPEN> ")
    alice.send(b"q")
    alice.until(b"NOTES>> ")
    alice.cmd("/", b"MAIN>> ")
    return_to_wwiv(alice)


def check_wani_pages(alice):
    alice.cmd("UI wani-bbs", b"UI preference saved.")
    alice.until(b"/> ")
    alice.cmd("layout 3 mnotes", b"/> ")
    alice.cmd("b #3", b"/board/3> ")
    alice.cmd("2", b"/board/3 read> ")
    assert b"#4" in alice.cmd(".", b"/board/3 pages> ")
    alice.cmd("cd /", b"/> ")
    return_to_wwiv(alice)


def check_restart(start):
    with closing(start(profile="rtbbs")) as server, closing(Client(server.port)) as alice:
        alice.until()
        alice.cmd("LOGIN alice", b"> ")
        assert b"WWIV / Liner Notes  [BBS]" not in alice.cmd(PASSWORD, MAIN)
        alice.cmd("D", SETUP)
        assert b"3 : Shared child" in alice.cmd("SCANSET", SETUP)
        alice.cmd("Q", MAIN)
        assert b"Second body" in alice.cmd("N", NEWS)
        alice.cmd("Q", MAIN)


def check_raw_reply(binary, notes, members, catalog, admins, vault):
    with closing(
        Server(str(binary), notes, members=members, catalog=catalog, admins=admins, vault=vault)
    ) as seed:
        with closing(Raw(seed.port)) as raw:
            auth(raw, "alice")
            assert cmd(raw, "BOARD 3").startswith(b"BOARD 3 ")
            parent, title, body = read(raw, 4)
            assert (parent, title, body.rstrip("\r\n")) == (2, "Reply title", "Reply body"), (
                parent,
                title,
                body,
            )


def capture_sessions(output, start, capture_helper):
    output.mkdir(parents=True, exist_ok=True)
    for lang_index, language in enumerate(("en", "ja")):
        with closing(start(language, zhelper=capture_helper)) as server:
            for width_index, width in enumerate((40, 60, 80, 120)):
                with closing(Client(server.port)) as client:
                    login(client, f"reader{4 * lang_index + width_index}")
                    client.cmd("D", SETUP)
                    client.cmd("lang " + language, SETUP)
                    client.cmd("Q", MAIN)
                    capture(client, output, language, width)
    print("Captured WWIV BBS/PDS from Telnet at 40, 60, 80, 120 columns in ja/en")


def run(binary, vaultctl, output=None, door=True, loopback=False, capture_helper=None):
    with tempfile.TemporaryDirectory(prefix="ln-wwiv-") as tmp:
        root = Path(tmp)
        notes, members, catalog, admins, vault = (
            root / name for name in ("notes", "members", "catalog", "admins", "vault")
        )
        seed_boards_and_files(catalog, root, vaultctl, vault)
        options = configure_door(root, loopback)

        def start(language="en", profile="wwiv", zhelper=None):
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
                zhelper=zhelper,
                options=options + ["--ui-default", profile],
            )

        seed_members_and_articles(binary, notes, members, catalog, admins)
        with ExitStack() as stack:
            server = stack.enter_context(closing(start()))
            alice = stack.enter_context(closing(Client(server.port)))
            bob = stack.enter_context(closing(Client(server.port)))
            login(alice, "alice")
            login(bob, "bob")
            select_shared_child(alice, bob)
            check_pds_search(alice)
            selected = select_utility_directory(alice)
            check_batch_selection(alice, selected)

            check_reply_and_scan_settings(alice)

            check_news_resume(bob)
            check_reply_keeps_mail(alice)
            if door:
                check_door_return(alice)
            check_quiet_help(alice)
            check_mmm_reply(alice)
            check_wani_pages(alice)

        check_restart(start)
        check_raw_reply(binary, notes, members, catalog, admins, vault)
        if output:
            capture_sessions(output, start, capture_helper)
    print(
        "PASS WWIV Telnet BBS/PDS, shared boards, read marks, editor, mail, restart and cross-UI replies"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=lambda arg: Path(arg).resolve())
    parser.add_argument("vaultctl", type=lambda arg: Path(arg).resolve())
    parser.add_argument("--output", type=Path)
    parser.add_argument("--without-door", action="store_true")
    parser.add_argument("--loopback", action="store_true")
    parser.add_argument("--capture-helper", type=lambda arg: Path(arg).resolve())
    args = parser.parse_args()
    run(
        args.binary,
        args.vaultctl,
        args.output,
        not args.without_door,
        args.loopback,
        args.capture_helper,
    )
