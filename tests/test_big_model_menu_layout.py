"""Capture BIG-Model's menus over Telnet in a disposable BBS."""

import argparse
from contextlib import ExitStack, closing
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_big_model_ui import ARTICLE, BOARD, ID, INDEX, MAIN, ids
from test_board import Server
from test_members import PASSWORD, auth
from test_mmm_ui import post
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize


def login(stack, server, name, width=80, rows=24, language="en"):
    client = stack.enter_context(closing(Client(server.port)))
    client.until(ID if language == "en" else "会員ID > ".encode())
    resize(client, width, rows)
    client.cmd(name, b"Password> ")
    screen = client.cmd(PASSWORD, MAIN)
    assert PASSWORD.encode() not in screen
    return client


def toggle_expert(client):
    # Saving the member setting is asynchronous. Do not repeat the toggle on
    # timeout: the first write may already have committed.
    try:
        client.cmd("1", b"SETUP> ")
    except TimeoutError:
        raise AssertionError(
            f"expert toggle timeout, received={len(client.buf)}, state={client.state}"
        ) from None


def run(binary, output, baseline):
    records = []
    with tempfile.TemporaryDirectory(prefix="ln-big-model-menu-") as temporary:
        root = Path(temporary)
        catalog, admins, vault = (root / name for name in ("catalog", "admins", "vault"))
        catalog.write_text(
            "1|0|all|member|Lobby / ロビー\n2|1|all|member|Workshop / 工作室\n"
            "3|1|g1|g1|Hidden SIG\n",
            encoding="utf8",
        )
        subprocess.run(
            [binary.with_name("vaultctl"), "init", vault], check=True, capture_output=True
        )

        def server(language="en", interactive=True):
            return Server(
                str(binary),
                root / "notes",
                members=root / "members",
                catalog=catalog,
                admins=admins if admins.exists() else None,
                vault=vault,
                language=language,
                menu=interactive,
                telnet=interactive,
                options=[
                    "--ui-default",
                    "big-model" if interactive else "rtbbs",
                    "--ui-policy",
                    "MEMBERS",
                    "--ui-allow",
                    "rtbbs,big-model,mmm",
                ],
            )

        with closing(server(interactive=False)) as raw_server:
            for name in ("moderator", "writer"):
                with closing(Raw(raw_server.port)) as raw:
                    auth(raw, name, True)
        admins.write_text("1\n", encoding="ascii")
        time.sleep(1.05)
        with ExitStack() as stack:
            starter = stack.enter_context(closing(server()))
            writer = login(stack, starter, "writer")
            writer.cmd("B", b"SIG> ")
            writer.cmd("1", BOARD)
            writer.cmd("W", b"Title> ")
            post(
                writer,
                "Field notes / 日本語の件名と長い題名".encode(),
                b"Example body with separate paragraph.",
                BOARD,
            )
        time.sleep(1.05)

        for language in ("en", "ja"):
            for width, rows in ((40, 24), (60, 24), (80, 24), (120, 40)):
                with ExitStack() as stack:
                    bbs = stack.enter_context(closing(server(language)))
                    # Both accounts remain online throughout the pair of captures.
                    peers = {
                        name: login(stack, bbs, name, width, rows, language)
                        for name in ("moderator", "writer")
                    }
                    for name, client in peers.items():
                        other = "writer" if name == "moderator" else "moderator"

                        def capture(scene, payload):
                            screen = payload.decode("utf-8")
                            assert PASSWORD not in screen and "Hidden SIG" not in screen, (
                                scene,
                                screen,
                            )
                            widths = [cell_count(row) for row in screen.splitlines()]
                            if not baseline and scene in (
                                "main",
                                "list",
                                "article",
                                "news",
                                "telegram",
                            ):
                                assert max(widths) <= width, (scene, width, screen)
                            if not baseline and scene == "main":
                                lines = screen.splitlines()
                                borders = [
                                    i for i, line in enumerate(lines) if re.fullmatch(r"=+", line)
                                ]
                                assert len(borders) == 2, screen
                                top, bottom = borders
                                assert all(
                                    w == min(74, width - 1) for w in widths[top : bottom + 1]
                                ), screen
                                keys = [
                                    re.findall(r"\[([A-Z])\]", row)
                                    for row in lines[top + 1 : bottom]
                                ]
                                if width >= 80:
                                    assert keys == [
                                        list("BMT"),
                                        list("CNU"),
                                        list("EOW"),
                                        list("HPX"),
                                    ], screen
                            if not baseline and scene == "extensions":
                                assert ("MANAGE" in screen) == (name == "moderator"), screen
                            if output:
                                path = f"{scene}-{language}-{width}x{rows}-{name}.raw"
                                (output / path).write_bytes(payload)
                                records.append(
                                    {"screen": path, "max_width": max(widths), "lines": len(widths)}
                                )
                            return payload

                        capture("main", client.cmd("?", MAIN))
                        capture("sig", client.cmd("B", b"SIG> "))
                        capture("board", client.cmd("1", BOARD))
                        listing = capture("list", client.cmd("R", INDEX))
                        assert ids(listing) == [1], listing
                        assert b"Example body" in capture("article", client.cmd("R 1", ARTICLE))
                        client.cmd("/", MAIN)
                        capture("mail", client.cmd("M", b"MAIL> "))
                        client.cmd("0", MAIN)
                        client.cmd("P", b"FILES> ")
                        capture("files", client.cmd("?", b"FILES> "))
                        client.cmd("0", MAIN)
                        task = (
                            b"Task number (0 cancels) > "
                            if language == "en"
                            else "送り先タスク番号 (0 中止) > ".encode()
                        )
                        assert other.encode() in capture("telegram", client.cmd("T", task))
                        client.cmd("0", MAIN)
                        assert other.encode() in capture("connections", client.cmd("W", MAIN))
                        capture("settings", client.cmd("U", b"SETUP> "))
                        client.cmd("5", b"> ")
                        client.cmd("1970-01-02", b"SETUP> ")
                        client.cmd("0", MAIN)
                        latest = capture("news", client.cmd("O", b"NEWS> "))
                        assert ids(latest) == [1], latest
                        client.cmd("Q", MAIN)
                        capture("extensions", client.cmd("+", b"LINER> "))
                        client.cmd("0", MAIN)
                        client.cmd("U", b"SETUP> ")
                        toggle_expert(client)
                        quiet = capture("expert", client.cmd("0", MAIN))
                        assert b"BIG-Model |" not in quiet, quiet
                        capture("expert-help", client.cmd("H", MAIN))
                        client.cmd("U", b"SETUP> ")
                        toggle_expert(client)

    if output:
        (output / "screens.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf8")
    print("PASS BIG-Model Telnet screens: 2 languages, 4 sizes, 2 roles, standard/expert")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=lambda name: Path(name).resolve())
    parser.add_argument("--output", type=Path)
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
    run(args.binary, args.output, args.baseline)
