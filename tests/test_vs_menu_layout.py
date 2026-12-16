"""Capture VS menus and article screens from real Telnet sessions."""

import argparse
import re
from contextlib import closing
from pathlib import Path
import subprocess
import tempfile
import time

from test_board import Server
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize
from test_vs_ui import BOARD, MAIN, NEWS, OPTIONS, READ


def capture(binary, output, baseline):
    output.mkdir(exist_ok=True)
    for language in ("en", "ja"):
        with tempfile.TemporaryDirectory(prefix="ln-vs-layout-") as temp:
            root = Path(temp)
            notes, members, catalog, admins, vault = (
                root / name for name in ("notes", "members", "catalog", "admins", "vault")
            )
            db = ["--database-structured", str(root / "state.sqlite")]
            catalog.write_text(
                "1|0|all|member|General\n2|1|all|member|Lab\n3|1|g1|g1|Restricted fixture\n",
                encoding="ascii",
            )
            source = root / "payload"
            source.write_bytes(b"Sample file\n")
            subprocess.run(
                [binary.with_name("vaultctl"), "init", vault], check=True, capture_output=True
            )
            subprocess.run(
                [binary.with_name("vaultctl"), "import", vault, source, "DEMO.TXT", "Test file"],
                check=True,
                capture_output=True,
            )
            legacy = root / "legacy"
            (legacy / "vault").mkdir(parents=True)
            (vault / "index.dat").rename(legacy / "vault" / "index.dat")
            subprocess.run(
                [binary.with_name("dbconvert"), db[1], legacy],
                input="vault/index.dat\n",
                text=True,
                check=True,
                capture_output=True,
            )
            with closing(
                Server(str(binary), notes, members=members, catalog=catalog, options=db)
            ) as server:
                for user in ("alice", "bob", "observer"):
                    with closing(Raw(server.port)) as raw:
                        auth(raw, user, True)
            admins.write_text("1\n", encoding="ascii")
            with closing(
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
                    options=db + OPTIONS,
                )
            ) as server:

                def login(client, user):
                    client.until(b"VS ID> ")
                    client.cmd("LOGIN " + user, b"Password> ")
                    assert PASSWORD.encode() not in client.cmd(PASSWORD, MAIN)

                def send_mail(client, user):
                    client.cmd("M", b"Mail> ")
                    client.cmd("W " + user, b"Title> ")
                    client.cmd("Fixture letter with a long subject for narrow terminals", b"Text> ")
                    client.cmd("Fixture mail body", b"Text> ")
                    client.cmd("/POST", b"Mail> ")
                    client.cmd("Q", MAIN)

                with closing(Client(server.port)) as writer:
                    login(writer, "alice")
                    for command, body in (
                        (
                            "D;W;#1;A long subject for narrow terminals and article-list wrapping;Y",
                            "First body",
                        ),
                        ("D;W;#1;Second base;Y", "Second body"),
                        ("D;R;#1;1;A first reply;Y", "Reply one"),
                        ("D;R;#1;3;Nested reply;Y", "Reply to the reply"),
                    ):
                        writer.cmd(command, b"Text> ")
                        writer.cmd(body, b"Text> ")
                        writer.cmd("/POST", BOARD)
                    writer.cmd("Q", MAIN)
                    send_mail(writer, "bob")
                time.sleep(1.05)
                with closing(Client(server.port)) as observer:
                    login(observer, "observer")
                    send_mail(observer, "alice")
                    for width in (40, 60, 80, 120):
                        for role, user in (("admin", "alice"), ("member", "bob")):
                            with closing(Client(server.port)) as client:
                                login(client, user)
                                resize(client, width, 24)

                                def save(name, frame, check=True):
                                    decoded = frame.decode("utf-8")
                                    assert PASSWORD not in decoded
                                    if not baseline and check:
                                        assert (
                                            max(map(cell_count, decoded.splitlines())) <= width
                                        ), (name, language, width, role, decoded)
                                    (output / f"{name}-{language}-{width}-{role}.raw").write_bytes(
                                        frame
                                    )

                                main = client.cmd("H", MAIN)
                                save("main", main)
                                if not baseline:
                                    sections = (
                                        (
                                            "News and files",
                                            "Communication",
                                            "User",
                                            "Boards and mail",
                                            "Information",
                                            "Commands",
                                        )
                                        if language == "en"
                                        else (
                                            "ニュース・新着",
                                            "通信",
                                            "ユーザー",
                                            "ボード・メール",
                                            "情報",
                                            "その他",
                                        )
                                    )
                                    positions = [
                                        main.index(title.encode("utf-8")) for title in sections
                                    ]
                                    assert positions == sorted(positions), main
                                    assert (b"MANAGE" in main) == (role == "admin")
                                    if width == 80:
                                        assert any(
                                            line.count(b" | ") == 2 for line in main.splitlines()
                                        ), main
                                client.cmd("X", MAIN)
                                assert b"VS | " not in client.cmd("", MAIN)
                                save("quiet-help", client.cmd("H", MAIN))
                                client.cmd("X", MAIN)
                                save("tree", client.cmd("B", b"Tree> "))
                                targets = client.cmd("*", b"Tree> ")
                                assert b"#1  General" in targets, targets
                                save("tree-help", client.cmd("H", b"Tree> "))
                                save("board", client.cmd("1", BOARD))
                                save("titles", client.cmd("L 1", BOARD))
                                save("read", client.cmd("R 3", READ))
                                save("read-help", client.cmd("H", READ))
                                save("related", client.cmd("S", b"Related> "))
                                save("related-help", client.cmd("H", b"Related> "))
                                client.cmd("Q", READ)
                                client.cmd("Q", BOARD)
                                client.cmd("W", b"Title> ")
                                client.cmd("Uncommitted article", b"Text> ")
                                client.cmd("Fixture editor body", b"Text> ")
                                save("editor", client.cmd("/H", b"Text> "))
                                save("submit", client.cmd("//", b"Submit (Y/A/L/N)> "))
                                client.cmd("N", BOARD)
                                client.cmd("Q", MAIN)
                                save("pointer", client.cmd("P", b"Pointer> "))
                                client.cmd("T", b"Pointer> ")
                                client.cmd("Q", MAIN)
                                save("news-start", client.cmd("N", b"News board> "))
                                save("news", client.cmd("", NEWS))
                                save("news-help", client.cmd("H", NEWS))
                                client.cmd("Q", MAIN)
                                save("user", client.cmd("U", b"User> "))
                                save("settings", client.cmd("B", b"Preferences> "))
                                client.cmd("N RELATED", b"Preferences> ")
                                client.cmd("Q", b"User> ")
                                client.cmd("Q", MAIN)
                                continuous = client.cmd("NA", MAIN)
                                save("news-automatic", continuous)
                                assert b"VS | News reader" not in continuous
                                assert "VS | ニュース逐次読み".encode() not in continuous
                                client.cmd("U", b"User> ")
                                client.cmd("B", b"Preferences> ")
                                client.cmd("N NUMBER", b"Preferences> ")
                                client.cmd("Q", b"User> ")
                                client.cmd("Q", MAIN)
                                save("direct", client.cmd("D", b"Direct> "))
                                save("direct-help", client.cmd("H", b"Direct> "))
                                client.cmd("Q", MAIN)
                                inbox = client.cmd("M", b"Mail> ")
                                save("mail-list", inbox)
                                mail_id = re.search(rb"(?m)^#([0-9]+) ", inbox).group(1)
                                save("mail", client.cmd("H", b"Mail> "))
                                displayed = client.cmd(b"R " + mail_id, b"Mail> ")
                                assert b"Fixture mail body" in displayed, displayed
                                save("mail-body", displayed)
                                save("mail-reader", client.cmd("H", b"Mail> "))
                                client.cmd("Q", MAIN)
                                client.cmd("F", b"Files> ")
                                save("files", client.cmd("H", b"Files> "))
                                save("file-list", client.cmd("L", b"Files> "))
                                save("file-detail", client.cmd("R 1", b"Files> "))
                                save("finder", client.cmd("F", b"Finder> "))
                                client.cmd("Q", b"Files> ")
                                save("batch", client.cmd("B", b"Batch> "))
                                client.cmd("A 1", b"Batch> ")
                                assert b"#1 pending" in client.cmd("L", b"Batch> ")
                                client.cmd("D 1", b"Batch> ")
                                assert b"#1 pending" not in client.cmd("L", b"Batch> ")
                                client.cmd("Q", b"Files> ")
                                client.cmd("Q", MAIN)
                                client.cmd("C", b"Chat> ")
                                save("chat", client.cmd("/?", b"Chat> "))
                                save("peers", client.cmd("/W", b"Chat> "))
                                client.cmd("//", MAIN)
                                print(language, width, role, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output:
        capture(args.binary.resolve(), args.output, args.baseline)
    else:
        with tempfile.TemporaryDirectory() as directory:
            capture(args.binary.resolve(), Path(directory), args.baseline)
