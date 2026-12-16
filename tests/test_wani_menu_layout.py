"""Capture WANI-BBS menus on real Telnet connections with disposable data."""

import argparse
from contextlib import ExitStack, closing
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_board import Server
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize
from test_wani_bbs_ui import BOARD, EDITOR, INDEX, MAIN, PAGES, READ, PROFILE, post


def capture(binary, output, baseline):
    reports = {}
    with tempfile.TemporaryDirectory(prefix="ln-wani-menus-") as temporary:
        root = Path(temporary)
        catalog, admins, vault = (root / name for name in ("catalog", "admins", "vault"))
        catalog.write_text(
            "1|0|all|member|Notes / ノート\n2|0|all|member|Flat / 掲示板\n3|1|g1|g1|Hidden Board\n",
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
                options=PROFILE if interactive else [],
                telnet=interactive,
                menu=interactive,
            )

        def login(stack, active, name, lang="en", width=80, rows=24):
            client = stack.enter_context(closing(Client(active.port)))
            client.until(b"Login> " if lang == "en" else "ログイン> ".encode())
            resize(client, width, rows)
            client.cmd("login " + name, b"Password> ")
            response = client.cmd(PASSWORD, MAIN)
            assert PASSWORD.encode() not in response
            return client, response

        with closing(server(interactive=False)) as active:
            for name in ("moderator", "writer"):
                with closing(Raw(active.port)) as seed:
                    auth(seed, name, True)
        admins.write_text("1\n", encoding="ascii")
        time.sleep(1.05)
        with ExitStack() as stack:
            active = stack.enter_context(closing(server()))
            client, _ = login(stack, active, "moderator")
            client.cmd("board #1", BOARD)
            post(client, "Notebook / ノートの表紙", "Cover fixture", BOARD)
            client.cmd("1", READ)
            post(client, "Page / 多段返信の件名", "Page fixture", READ, "W")
            client.cmd("cd /", MAIN)
            client.cmd("layout 2 flat", MAIN)
            client.cmd("board #2", b"/board/2> ")
            post(client, "Flat article / 日本語の長い件名", "Article fixture", b"/board/2> ")
            client.cmd("cd /", MAIN)
            client.cmd("topic -w Reference / 検証用伝言", MAIN)
        time.sleep(1.05)

        for lang in ("en", "ja"):
            for width, rows in ((40, 24), (60, 24), (80, 24), (120, 40)):
                with ExitStack() as stack:
                    active = stack.enter_context(closing(server(lang)))
                    for role in ("moderator", "writer"):
                        client, response = login(stack, active, role, lang, width, rows)

                        def save(name, result):
                            screen = result.decode("utf8")
                            assert PASSWORD not in screen and "Hidden Board" not in screen
                            lines = screen.splitlines()
                            max_width = max(map(cell_count, lines), default=0)
                            if not baseline and name != "login":
                                assert max_width <= width, (name, width, screen)
                            if not baseline and name == "settings":
                                assert ("manage" in screen) == (role == "moderator"), screen
                            if output:
                                path = f"{name}-{lang}-{width}x{rows}-{role}.raw"
                                (output / path).write_bytes(result)
                                reports[path] = {"columns": max_width, "lines": len(lines)}
                            return result

                        save("login", response)
                        save("root", client.cmd("?", MAIN))
                        save("directory", client.cmd("b", b"/board> "))
                        save("notes-board", client.cmd("1", BOARD))
                        assert (
                            b"Note #1" if baseline or lang == "en" else "ノート #1".encode()
                        ) in save("note-index", client.cmd("l", INDEX))
                        assert b"Cover fixture" in save("cover", client.cmd("1", READ))
                        assert (
                            b"Page 1  #" if baseline or lang == "en" else "ページ 1  #".encode()
                        ) in save("pages", client.cmd(".", PAGES))
                        assert b"Page fixture" in save("page-body", client.cmd("1", READ))
                        client.cmd("cd /", MAIN)
                        save("flat-board", client.cmd("board #2", b"/board/2> "))
                        assert (
                            b"Article #" if baseline or lang == "en" else "記事 #".encode()
                        ) in save("articles", client.cmd("l", b"/board/2 index> "))
                        assert b"Article fixture" in save(
                            "article-body", client.cmd("3", b"/board/2 read> ")
                        )
                        client.cmd("cd /", MAIN)
                        client.cmd("mail", b"/system/mail> ")
                        save("mail", client.cmd("?", b"/system/mail> "))
                        client.cmd("cd /", MAIN)
                        client.cmd("p", b"/pool> ")
                        save("pool", client.cmd("?", b"/pool> "))
                        client.cmd("cd /", MAIN)
                        assert b"Topic #1" in save("topic", client.cmd("topic all", MAIN))
                        save("topic-help", client.cmd("help topic", MAIN))
                        save("settings", client.cmd("s", b"/system> "))
                        client.cmd("cd /", MAIN)
                        client.cmd("edit", EDITOR)
                        save("editor", client.cmd("?", EDITOR))
                        client.cmd("Q", b"(y/N)> ")
                        client.cmd("y", MAIN)
    if output:
        (output / "screens.json").write_text(json.dumps(reports, indent=2) + "\n", encoding="utf8")
    print("PASS WANI-BBS terminal menus: 2 languages, 4 dimensions, 2 roles")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=lambda name: Path(name).resolve())
    parser.add_argument("--output", type=Path)
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
    capture(args.binary, args.output, args.baseline)
