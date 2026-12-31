"""Verify NET-COCK menu routes and capture the real Telnet byte stream."""

from contextlib import closing
from pathlib import Path
import re
import subprocess
import tempfile

from menu_capture_fixture import (
    observed_menu_cases,
    run_raw_capture,
    save_menu_frame,
    start_observed_menu,
)
from test_members import PASSWORD
from test_net_cock_ui import MENU, PROFILE, READ
from test_telnet import Client
from vault_fixture import stage_legacy_index
from terminal_screen_fixture import resize


def prepare_vault(root, binary, vault, data):
    payload = root / "file"
    payload.write_bytes(b"Fixture payload\n")
    legacy = stage_legacy_index(
        root, binary.with_name("vaultctl"), vault, payload, name="DEMO.TXT", description="Test file"
    )
    subprocess.run(
        [binary.with_name("dbconvert"), data[1], legacy],
        input="vault/index.dat\n",
        text=True,
        check=True,
        capture_output=True,
    )


def login_observer(observer):
    observer.until(b"ID> ")
    observer.cmd("LOGIN observer", b"Password> ")
    observer.cmd(PASSWORD, MENU)


def capture_login(client, save, user, width, role, baseline):
    client.until(b"ID> ")
    resize(client, width, 24)
    save("prelogin", client.cmd("?", b"ID> "))
    client.cmd("LOGIN " + user, b"Password> ")
    save("login", client.cmd(PASSWORD, MENU), False)
    main = client.cmd("?", MENU)
    save("main", main)
    if not baseline:
        numbers = re.findall(rb"(?m)^(\d+)\.", main)
        assert list(map(int, numbers)) == list(range(1, 10 if role == "admin" else 7))
    save("member", client.cmd("1", MENU))
    client.cmd("0", MENU)


def open_boards(client, save, role):
    save("boards", client.cmd("2", MENU))
    save("groups", client.cmd("1", b"Board> "))
    nested = client.cmd("A", b"Board> ")
    save("nested", nested)
    if role == "member":
        assert b"Restricted fixture" not in nested
    client.cmd("0", b"Board> ")
    client.cmd("1", READ)


def capture_reading(client, save, width, role, write, baseline):
    if role == "admin" and width == 40:
        client.cmd("W", b"Title> ")
        client.cmd("Interleaved article with a long title", b"Text> ")
        client.cmd("Fixture body", b"Text> ")
        client.cmd(".", write)
        client.cmd("Y", READ)
    save("header", client.cmd("1", READ))
    save("titles", client.cmd("A", READ))
    save("read", client.cmd("?", READ))
    client.cmd("W", b"Title> ")
    client.cmd("Uncommitted article", b"Text> ")
    client.cmd("Fixture body", b"Text> ")
    confirmation = client.cmd(".", write)
    save("write", confirmation)
    if not baseline:
        assert b"Y / Enter" in confirmation and b"Fixture body" not in confirmation
    client.cmd("N", READ)
    client.cmd("Q", MENU)


def capture_mail(client, save):
    save("mail-menu", client.cmd("3", MENU))
    client.cmd("MREAD", b"Mail> ")
    save("mail", client.cmd("?", b"Mail> "))
    client.cmd("Q", MENU)


def capture_pds(client, save):
    client.cmd("PDS", b"PDS> ")
    save("pds", client.cmd("?", b"PDS> "))
    save("file", client.cmd("1", b"PDS> "), False)
    client.cmd("S", b"PDS> ")
    save("batch", client.cmd("BATCH L", b"Batch> "))
    client.cmd("N", b"PDS> ")
    client.cmd("Q", MENU)


def capture_chat(client, save):
    client.cmd("CHAT", b"Chat> ")
    save("chat", client.cmd(".?", b"Chat> "))
    lines = client.cmd(".L", b"Chat> ")
    assert b"observer" in lines, lines
    save("lines", lines)
    client.cmd(".Q", MENU)


def capture_commands(client, save, baseline):
    save("extensions", client.cmd("EXCOM", MENU))
    client.cmd("MODE COMMAND", b"> ")
    commands = client.cmd("?", b"> ")
    save("command", commands)
    if not baseline:
        assert re.search(rb"(?m)^MODE +M ", commands), commands
        assert not re.search(rb"(?m)^MREAD +M ", commands), commands
    client.cmd("M MENU", MENU)


def capture_session(server, width, role, user, language, destination, baseline, write):
    with closing(Client(server.port)) as client:

        def save(name, payload, check=True):
            save_menu_frame(
                destination / f"{name}-{language}-{width}-{role}.raw",
                payload,
                password=PASSWORD,
                width=width,
                check_width=not baseline and check,
                context=(language, width, role, name),
            )

        capture_login(client, save, user, width, role, baseline)
        open_boards(client, save, role)
        capture_reading(client, save, width, role, write, baseline)
        capture_mail(client, save)
        capture_pds(client, save)
        capture_chat(client, save)
        capture_commands(client, save, baseline)
        print(language, width, role, flush=True)


def capture(binary, destination, baseline):
    destination.mkdir(exist_ok=True)
    for language in ("en", "ja"):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            catalog, vault = root / "catalog", root / "vault"
            catalog.write_text(
                "1|0|all|member|Free\n2|1|all|member|Lab\n3|1|g1|g1|Restricted fixture\n",
                encoding="ascii",
            )
            data = ["--database-structured", str(root / "state.sqlite")]
            prepare_vault(root, binary, vault, data)
            write = (
                b"Write (Y/N/T/E/C/Q)> " if language == "en" else "書込 (Y/N/T/E/C/Q)> ".encode()
            )
            with (
                closing(
                    start_observed_menu(
                        binary, root, catalog, vault, data=data, language=language, profile=PROFILE
                    )
                ) as server,
                closing(Client(server.port)) as observer,
            ):
                login_observer(observer)
                for width, role, user in observed_menu_cases():
                    capture_session(
                        server, width, role, user, language, destination, baseline, write
                    )


if __name__ == "__main__":
    run_raw_capture(capture, prefix="ln-net-cock-layout-")
