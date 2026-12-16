"""Verify NET-COCK menu routes and capture the real Telnet byte stream."""

import argparse
from contextlib import closing
from pathlib import Path
import re
import subprocess
import tempfile

from test_board import Server
from test_members import PASSWORD, auth
from test_net_cock_ui import MENU, PROFILE, READ
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize


def capture(binary, destination, baseline):
    destination.mkdir(exist_ok=True)
    for language in ("en", "ja"):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            notes, members, catalog, admins, vault = [
                root / n for n in ("notes", "members", "catalog", "admins", "vault")
            ]
            catalog.write_text(
                "1|0|all|member|Free\n2|1|all|member|Lab\n3|1|g1|g1|Restricted fixture\n",
                encoding="ascii",
            )
            data = ["--database-structured", str(root / "state.sqlite")]
            payload = root / "file"
            payload.write_bytes(b"Fixture payload\n")
            subprocess.run(
                [binary.with_name("vaultctl"), "init", vault], check=True, capture_output=True
            )
            subprocess.run(
                [binary.with_name("vaultctl"), "import", vault, payload, "DEMO.TXT", "Test file"],
                check=True,
                capture_output=True,
            )
            legacy = root / "legacy"
            (legacy / "vault").mkdir(parents=True)
            (vault / "index.dat").rename(legacy / "vault" / "index.dat")
            subprocess.run(
                [binary.with_name("dbconvert"), data[1], legacy],
                input="vault/index.dat\n",
                text=True,
                check=True,
                capture_output=True,
            )
            with closing(
                Server(str(binary), notes, members=members, catalog=catalog, options=data)
            ) as seed:
                for user in ("alice", "bob", "observer"):
                    with closing(Raw(seed.port)) as raw:
                        auth(raw, user, True)
            admins.write_text("1\n", encoding="ascii")
            write = (
                b"Write (Y/N/T/E/C/Q)> " if language == "en" else "書込 (Y/N/T/E/C/Q)> ".encode()
            )
            with (
                closing(
                    Server(
                        str(binary),
                        notes,
                        members=members,
                        catalog=catalog,
                        admins=admins,
                        vault=vault,
                        telnet=True,
                        menu=True,
                        language=language,
                        options=data + PROFILE,
                    )
                ) as server,
                closing(Client(server.port)) as observer,
            ):
                observer.until(b"ID> ")
                observer.cmd("LOGIN observer", b"Password> ")
                observer.cmd(PASSWORD, MENU)
                for width in (40, 60, 80, 120):
                    for role, user in (("admin", "alice"), ("member", "bob")):
                        with closing(Client(server.port)) as client:

                            def save(name, payload, check=True):
                                output = payload.decode("utf-8")
                                assert PASSWORD not in output
                                if not baseline and check:
                                    assert max(map(cell_count, output.splitlines())) <= width, (
                                        language,
                                        width,
                                        role,
                                        name,
                                        output,
                                    )
                                (destination / f"{name}-{language}-{width}-{role}.raw").write_bytes(
                                    payload
                                )

                            client.until(b"ID> ")
                            resize(client, width, 24)
                            save("prelogin", client.cmd("?", b"ID> "))
                            client.cmd("LOGIN " + user, b"Password> ")
                            save("login", client.cmd(PASSWORD, MENU), False)
                            main = client.cmd("?", MENU)
                            save("main", main)
                            if not baseline:
                                numbers = re.findall(rb"(?m)^(\d+)\.", main)
                                assert list(map(int, numbers)) == list(
                                    range(1, 10 if role == "admin" else 7)
                                )
                            save("member", client.cmd("1", MENU))
                            client.cmd("0", MENU)
                            save("boards", client.cmd("2", MENU))
                            save("groups", client.cmd("1", b"Board> "))
                            nested = client.cmd("A", b"Board> ")
                            save("nested", nested)
                            if role == "member":
                                assert b"Restricted fixture" not in nested
                            client.cmd("0", b"Board> ")
                            client.cmd("1", READ)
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
                                assert (
                                    b"Y / Enter" in confirmation
                                    and b"Fixture body" not in confirmation
                                )
                            client.cmd("N", READ)
                            client.cmd("Q", MENU)
                            save("mail-menu", client.cmd("3", MENU))
                            client.cmd("MREAD", b"Mail> ")
                            save("mail", client.cmd("?", b"Mail> "))
                            client.cmd("Q", MENU)
                            client.cmd("PDS", b"PDS> ")
                            save("pds", client.cmd("?", b"PDS> "))
                            save("file", client.cmd("1", b"PDS> "), False)
                            client.cmd("S", b"PDS> ")
                            save("batch", client.cmd("BATCH L", b"Batch> "))
                            client.cmd("N", b"PDS> ")
                            client.cmd("Q", MENU)
                            client.cmd("CHAT", b"Chat> ")
                            save("chat", client.cmd(".?", b"Chat> "))
                            lines = client.cmd(".L", b"Chat> ")
                            assert b"observer" in lines, lines
                            save("lines", lines)
                            client.cmd(".Q", MENU)
                            save("extensions", client.cmd("EXCOM", MENU))
                            client.cmd("MODE COMMAND", b"> ")
                            commands = client.cmd("?", b"> ")
                            save("command", commands)
                            if not baseline:
                                assert re.search(rb"(?m)^MODE +M ", commands), commands
                                assert not re.search(rb"(?m)^MREAD +M ", commands), commands
                            client.cmd("M MENU", MENU)
                            print(language, width, role, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output is not None:
        capture(args.binary.resolve(), args.output, args.baseline)
    else:
        with tempfile.TemporaryDirectory(prefix="ln-net-cock-layout-") as tmp:
            capture(args.binary.resolve(), Path(tmp), args.baseline)
