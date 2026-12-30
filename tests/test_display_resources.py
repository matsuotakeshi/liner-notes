#!/usr/bin/env python3
"""Check external resources over real Telnet sessions and the RAW boundary."""

from contextlib import ExitStack, closing
import hashlib
import os
from pathlib import Path
import re
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

from display_menu_inventory import guide_names
from test_board import Server, post
from test_mail import listing as raw_mail, send as send_mail
from test_mail_resources import MailConnector, files as raw_mail_files
from test_members import PASSWORD, auth
from test_runtime import Client as Raw, test_wait_timeout
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize


def put(root, rel, data):
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(data, bytes):
        path.write_bytes(data)
    else:
        path.write_text(data, encoding="utf-8")


def validate(runtime, options):
    return subprocess.run(
        [runtime, "--check-display-resources", *options],
        capture_output=True,
        check=False,
        timeout=10,
    )


def check_validation_mode(runtime, options):
    """Strict checking never starts a listener or recovers from a missing locale."""
    # Invalid policy is reported before language syntax, both before usage.
    for args, expected, absent in (
        (["--ui-policy", "invalid", "--lang", "../en"], b"invalid UI policy", b"invalid --lang"),
        (["--lang", "../en"], b"malformed", b"usage: runtime"),
        ([*options, "--lang", "fr-CA", "0"], b"usage: runtime", b"not registered"),
    ):
        result = validate(runtime, args)
        assert result.returncode == 2 and expected in result.stderr, result
        assert absent not in result.stderr and b"LISTEN" not in result.stdout, result
    for args in ([], [*options, "0"]):
        result = validate(runtime, args)
        assert result.returncode == 2 and b"usage: runtime" in result.stderr, result
        assert b"display resources: OK" not in result.stdout, result
    for tag, reason in (("../en", b"malformed"), ("fr-CA", b"not registered")):
        result = validate(runtime, [*options, "--lang", tag])
        assert result.returncode == 2 and reason in result.stderr, result
        assert b"display resources: OK" not in result.stdout, result
    result = validate(runtime, [*options, "--lang", "EN"])
    assert result.returncode == 0 and result.stdout.strip() == b"display resources: OK", result


def read_until(sock, marker):
    data = b""
    while marker not in data:
        packet = sock.recv(4096)
        assert packet, data
        data += packet
    return data


def connect(runtime, args, interactive=True):
    with subprocess.Popen(
        [runtime, *args, "0"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    ) as server:
        try:
            ready = server.stdout.readline().decode().strip().split()
            assert ready[:2] == ["LISTEN", "127.0.0.1"], (
                ready,
                server.stderr.read() if server.poll() is not None else b"",
            )
            with socket.create_connection(("127.0.0.1", int(ready[2])), timeout=5) as sock:
                if interactive:
                    start = read_until(sock, b"> ")
                    sock.sendall(b"PING\r\n")
                    assert b"PONG\r\n" in read_until(sock, b"> ")
                    return start
                sock.sendall(b"PING\r\n")
                return read_until(sock, b"PONG\r\n")
        finally:
            server.terminate()
            server.wait(timeout=5)


PROFILES = (
    "rtbbs",
    "mmm",
    "mash",
    "ktbbs",
    "big-model",
    "wani-bbs",
    "net-cock",
    "vs",
    "wwiv",
    "erika-k",
)
PROMPTS = (
    b"] > ",
    b"MAIN>> ",
    b"MAIN>> ",
    b"MAIN> ",
    b"BIG> ",
    b"/> ",
    b"Menu> ",
    b"VS> ",
    b"][General]: ",
    b"MAIN> ",
)


# Commands and markers are clients' existing routes, including NET-COCK's numbered
# member menu and profiles that render their service menu only on a help request.
SUBMENUS = {
    "mmm": (
        ("mail", b"MAIL>> ", ".", "MMM / Mail", "MMM / メール", "killmail ID confirm"),
        ("filer", b"FILER>> ", ".", "MMM / File library", "MMM / ファイル保管庫", "putbatch"),
        (
            "term",
            b"TERM>> ",
            ".",
            "MMM / Terminal settings",
            "MMM / 通信環境設定",
            "privacy FIELD MODE",
        ),
    ),
    "mash": (
        ("1", b"MAIL>> ", ".", "MASH | Mail", "MASH | メール", "killmail ID confirm"),
        (
            "5",
            b"FILER>> ",
            ".",
            "MASH | File library",
            "MASH | ファイル保管庫",
            "put [description]",
        ),
        ("3", b"TERM>> ", ".", "MASH | Personal settings", "MASH | 個人設定", "ingroup GROUP"),
    ),
    "ktbbs": (
        ("M", b"MAIL> ", "0", "KTBBS | Mail", "KTBBS | メール", "I #"),
        ("F -", b"FILE> ", "0", "KTBBS | Files", "KTBBS | ファイル", "XMODEM"),
        ("I", b"INSTALL> ", "0", "KTBBS | Terminal", "KTBBS | 端末設定", "pager on|off"),
    ),
    "big-model": (
        ("M", b"MAIL> ", "0", "BIG-Model | Mailbox", "BIG-Model | メールボックス", "K NUM confirm"),
        (
            "P",
            b"FILES> ",
            "0",
            "BIG-Model | Program library",
            "BIG-Model | ファイル保管庫",
            "U [DESC]",
        ),
        (
            "U",
            b"SETUP> ",
            "0",
            "BIG-Model | Terminal settings",
            "BIG-Model | 端末環境設定",
            "10 PROTOCOL",
        ),
    ),
    "wani-bbs": (
        (
            "mail",
            b"/system/mail> ",
            "cd /",
            "WANI-BBS | /system/mail",
            "WANI-BBS | /system/mail",
            "D ID confirm",
        ),
        (
            "cd /pool/UTILITY",
            b"/pool/UTILITY> ",
            "cd /",
            "WANI-BBS | /pool",
            "WANI-BBS | /pool",
            "w DESC",
        ),
        ("s", b"/system> ", "cd /", "WANI-BBS | /system", "WANI-BBS | /system", "subscriptions"),
    ),
    "net-cock": (
        ("MREAD", b"Mail> ", "Q", "NET-COCK | Mail board", "NET-COCK | メールボード", "P / F"),
        ("PDS", b"PDS> ", "Q", "NET-COCK | Program board", "NET-COCK | プログラムボード", "Z [ID]"),
        ("1", b"Menu> ", "0", "Member", "会員", "6.  PASS"),
    ),
    "vs": (
        ("M", b"Mail> ", "Q", "VS | Mailbox", "VS | メールボックス", "R [ID]"),
        ("F", b"Files> ", "Q", "VS | File board", "VS | ファイルボード", "CD path"),
        ("U", b"User> ", "Q", "VS | User settings", "VS | ユーザー設定", "T ON|OFF"),
    ),
    "wwiv": (
        ("M", b"Mail: ", "Q", "WWIV | Incoming mail", "WWIV | 受信メール", "A"),
        ("T", b"(0)-(/): ", "Q", "WWIV / Liner Notes  [PDS]", "WWIV / Liner Notes  [PDS]", "X"),
        (
            "D",
            b"TERM>> ",
            "Q",
            "WWIV | Terminal and environment",
            "WWIV | 端末・利用環境",
            "SCANSET RESET",
        ),
    ),
    "erika-k": (
        ("MAIL", b"MAIL> ", "/", "Electronic mail", "電子メール", "MX / UNREAD"),
        ("FJ UTILITY", b"FILE> ", "/", "File library", "ファイル保管庫", "FJ PATH"),
        ("MODE", b"MODE> ", "/", "Terminal / account settings", "端末／会員設定", "PAGER ON|OFF"),
    ),
}


def check_submenus(client, name, main, language, width, admin, binary, mail_id):
    for screen, (command, prompt, back, en, ja, key) in zip(
        ("mail", "files", "settings"), SUBMENUS[name]
    ):
        try:
            client.cmd(command, prompt)
            body = client.cmd("?", prompt).decode("utf-8")
        except TimeoutError as error:
            raise AssertionError(
                f"{name} {screen} menu did not reach {prompt!r} after {command!r}"
            ) from error
        assert (en if language == "en" else ja) in body and key in body, (name, screen, body)
        assert "@IF" not in body and "@COL" not in body, (name, screen, body)
        assert all(cell_count(line) <= width for line in body.splitlines()), (name, width, body)
        if screen == "files" and name in ("wani-bbs", "erika-k"):
            assert ("Path  " if language == "en" else "現在地  ") + "UTILITY" in body, body
        if name == "wani-bbs" and screen == "settings":
            assert ("  manage " in body) == admin, body
        if name == "vs" and screen == "mail":
            withdrawal = "Confirm withdrawal" if language == "en" else "取り消し確認"
            assert withdrawal not in body, body
            selected = client.cmd(f"R {mail_id}", prompt)
            assert b"Body from fixture" in selected, selected
            reader = client.cmd("?", prompt).decode("utf-8")
            assert withdrawal in reader, reader
        if name == "vs" and screen == "files":
            assert ("ZD " in body) == binary, body
        if name == "wwiv" and screen == "files":
            assert ("U [description]" in body) == binary and ("R ID " in body) == admin, body
            batch = client.cmd("X", b"Batch: ").decode("utf-8")
            assert (
                "WWIV | Batch transfer" if language == "en" else "WWIV | バッチ転送"
            ) in batch, batch
            assert ("PROTOCOL name" in batch) == binary and "Q " in batch, batch
            client.cmd("Q", prompt)
        client.cmd(back, main)
    if name == "wwiv":
        client.cmd("K", b"Sent mail: ")
        sent = client.cmd("?", b"Sent mail: ").decode("utf-8")
        assert "K ID " in sent and "E [ID]" not in sent, sent
        client.cmd("Q", main)


def check_submenu_charset(runtime, root):
    options = ["--display-dir", str(defaults), "--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mmm"]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                telnet=True,
                menu=True,
                language="ja",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        choices = client.cmd("CHARSET LIST")
        codec = next(
            (name for name in ("CP932", "Shift_JIS", "EUC-JP") if name.encode() in choices), None
        )
        if not codec:
            print("UNAVAILABLE: Japanese legacy charset for external submenu")
            return
        client.cmd(f"CHARSET {codec}")
        client.send(b"REGISTER kanauser\r\ncharset-submenu-8721\r\n")
        client.until()
        client.cmd("UI mmm", "UIの希望設定を保存しました。".encode(codec))
        client.until(b"MAIN>> ")
        client.cmd("term", b"TERM>> ")
        settings = client.cmd("?", b"TERM>> ")
        label = "MMM / 通信環境設定"
        assert label.encode(codec) in settings and label.encode() not in settings, settings
        print(f"PASS external submenu over Telnet with {codec}")


def check_board_and_reader_overrides(runtime, root):
    catalog = root / "catalog"
    put(
        root,
        "catalog",
        "1|0|all|member|General\n2|1|all|member|Public child\n3|1|g7|g7|Hidden child\n",
    )
    title = "Fixture @BOLD@ ${ITEM_ID}"
    password = "reader-test-only-8721"
    with (
        closing(
            Server(runtime, root / "board", members=root / "members", catalog=catalog)
        ) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "reader", create=True, password=password)
        article = post(client, title, "Visible article body")
    local = root / "local"
    put(local, "ui/mmm/ja/menus/board-enter-heading.txt", "移動先: ${ITEM_TITLE}\n")
    put(local, "ui/mmm/ja/lists/board-row.txt", "選択 ${ROW_NUMBER} / #${ITEM_ID} ${ITEM_TITLE}\n")
    put(local, "ui/wwiv/ja/lists/article-row.txt", "題名 ${ITEM_ID:04}  ${ITEM_TITLE}\n")
    put(
        local,
        "ui/wwiv/ja/reader/article-header.txt",
        "記事 ${ITEM_ID} / 掲示板 ${READ_SCOPE_BOARD} / ${ROW_AUTHOR}\n${ITEM_TITLE}\n",
    )
    put(local, "ui/wwiv/ja/menus/reader.txt", "登録済みの読書画面\n")
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,wwiv",
    ]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                catalog=catalog,
                telnet=True,
                menu=True,
                language="ja",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        resize(client, 40, 24)
        client.cmd("LOGIN reader", b"> ")
        client.cmd(password)
        saved = "UIの希望設定を保存しました。".encode()
        client.cmd("UI mmm", saved)
        client.until(b"MAIN>> ")
        root_boards = client.cmd("notes", b"NOTES>> ")
        assert "選択 1 / #1 General".encode() in root_boards, root_boards
        parent = client.cmd("1", b"NOTES>> ")
        assert "移動先: General".encode() in parent and "子ボード".encode() in parent, parent
        children = client.cmd("3", b"NOTES>> ")
        assert (
            "選択 1 / #2 Public child".encode() in children and b"Hidden child" not in children
        ), children
        client.cmd("/", b"MAIN>> ")
        client.cmd("UI wwiv", saved)
        client.until(b"][General]: ")
        titles = client.cmd("ST", b"Read: ")
        assert f"題名 {article:04}  {title}\r\n".encode() in titles and b"\x1b" not in titles, (
            titles
        )
        assert "登録済みの読書画面".encode() in client.cmd("?", b"Read: ")
        opened = client.cmd(str(article), b"Read: ")
        expected = f"記事 {article} / 掲示板 1 / reader\r\n{title}\r\n".encode()
        assert expected in opened and b"Visible article body" in opened and b"\x1b" not in opened, (
            opened
        )


def check_special_lists(runtime, root):
    catalog = root / "catalog"
    put(
        root,
        "catalog",
        "1|0|all|member|General\n2|1|all|member|Public child\n3|1|g7|g7|Hidden child\n",
    )
    password = "reader-test-only-8721"
    with (
        closing(
            Server(runtime, root / "board", members=root / "members", catalog=catalog)
        ) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "reader", create=True, password=password)
        article = post(client, "List fixture", "Visible article body")
        reply = post(client, "Reply fixture", "Visible reply body", article)
        client.send(b"BOARDS\r\n")
        client.expect(b"BOARDS")
        general, child = client.line(), client.line()
        assert general.startswith(b"#1 parent=0 depth=0 ") and general.endswith(b" General"), (
            general
        )
        assert child.startswith(b"  #2 parent=1 depth=1 ") and child.endswith(b" Public child"), (
            child
        )
        client.expect(b"END NEXT 0")
        client.send(f"TREE {article}\r\n".encode())
        client.expect(f"TREE {article}".encode())
        client.expect(f"#{article} parent=0 depth=0 List fixture".encode())
        client.expect(f"  #{reply} parent={article} depth=1 Reply fixture".encode())
        client.expect(b"END NEXT 0")

    local = root / "local"
    put(local, "ui/rtbbs/en/lists/board-row.txt", "Slot ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(
        local,
        "ui/rtbbs/en/lists/tree-row.txt",
        "Branch ${ITEM_ID} at ${ROW_DEPTH}: ${ITEM_TITLE}\n",
    )
    put(
        local,
        "ui/big-model/en/lists/article-row.txt",
        "Entry ${ROW_NUMBER_TEXT} ${ROW_CLOCK} ${ITEM_TITLE}\n",
    )
    put(
        local,
        "ui/erika-k/en/reader/append-heading.txt",
        "@IF ROW_IS_APPEND@Appendix@ELSE@Base@ENDIF@ ${ITEM_ID} ${ITEM_TITLE}\n",
    )
    put(local, "ui/erika-k/en/reader/append-end.txt", "Appendix listing finished\n")
    put(
        local,
        "common/en/lists/scan-row.txt",
        "Scan ${ROW_NUMBER} on ${ITEM_BOARD}: ${ITEM_TITLE}\n",
    )
    put(local, "ui/ktbbs/en/menus/enter.txt", "Local write menu: M, W, R, 0\n")
    put(local, "ui/ktbbs/en/menus/enter-prompt.txt", "Local write> ")
    put(local, "ui/ktbbs/en/menus/article-board.txt", "Select local board> ")
    put(local, "ui/big-model/en/menus/news-date.txt", "Local baseline date> ")
    put(
        local,
        "ui/big-model/en/lists/subscription-row.txt",
        "Scan target #${ITEM_ID}: ${ITEM_TITLE}\n",
    )
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
    ]

    for profile, gate, main in (
        ("rtbbs", b"] > ", b"] > "),
        ("big-model", b"ID > ", b"BIG> "),
        ("ktbbs", b"User ID > ", b"MAIN> "),
        ("erika-k", b"ID> ", b"MAIN> "),
        ("mmm", b"LOGIN>> ", b"MAIN>> "),
    ):
        with (
            closing(
                Server(
                    runtime,
                    root / "board",
                    members=root / "members",
                    catalog=catalog,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=[*options, "--ui-default", profile, "--ui-allow", profile],
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until(gate)
            client.cmd("LOGIN reader", b"> ")
            client.cmd(password, main)
            if profile == "rtbbs":
                page = client.cmd("B", main)
                assert b"Slot 2: Public child" in page and b"Hidden child" not in page, page
                tree = client.cmd(f"TREE {article}", main)
                assert f"Branch {reply} at 1: Reply fixture".encode() in tree, tree
            elif profile == "ktbbs":
                assert b"Local write menu" in client.cmd("E", b"Local write> ")
                client.cmd("W", b"Select local board> ")
                boards = client.cmd("?", b"Select local board> ")
                assert b"General" in boards and b"Hidden child" not in boards, boards
                client.cmd("0", main)
                extensions = client.cmd("!", b"LINER> ")
                assert b"draft" in extensions and b"manage" not in extensions, extensions
                client.cmd("0", main)
            elif profile == "big-model":
                client.cmd("B", b"SIG> ")
                client.cmd("1", b"BOARD> ")
                page = client.cmd("R", b"LIST> ")
                assert re.search(rb"Entry %05d \d{2}:\d{2}:\d{2} List fixture" % article, page), (
                    page
                )
                assert b"Visible article body" in client.cmd(f"R {article}", b"ARTICLE> ")
                client.cmd("/", main)
                client.cmd("U", b"SETUP> ")
                client.cmd("6 #2 #1", b"SETUP> ")
                targets = client.cmd("7", b"SETUP> ")
                assert targets.index(b"Scan target #2: Public child") < targets.index(
                    b"Scan target #1: General"
                )
                assert b"Hidden child" not in targets
                client.cmd("6 RESET", b"SETUP> ")
                client.cmd("5", b"Local baseline date> ")
                client.cmd("1970-01-02", b"SETUP> ")
                client.cmd("0", main)
                scan = client.cmd("O", b"NEWS> ")
                assert b"BIG-Model | New headlines" in scan and b"Entry " in scan, scan
            elif profile == "erika-k":
                page = client.cmd(f"BR {article}", b"APPEND> ")
                assert page.index(f"Base {article} List fixture".encode()) < page.index(
                    b"Visible article body"
                ), page
                assert page.index(f"Appendix {reply} Reply fixture".encode()) < page.index(
                    b"Visible reply body"
                ), page
                assert b"Appendix listing finished" in page, page
            else:
                page = client.cmd("new", b"NEW>> ")
                assert b"Scan 1 on 1: List fixture" in page, page
                assert b"Visible article body" in client.cmd("1", b"NEW>> ")


def check_service_lists(runtime, root):
    vault = root / "vault"
    source = root / "payload"
    source.write_bytes(b"local resource fixture\n")
    vaultctl = Path(runtime).with_name("vaultctl")
    for args in (
        ("init", vault),
        ("board-set", vault, "-", "all", "member"),
        ("board-set", vault, "UTILITY", "all", "member"),
        ("board-set", vault, "PRIVATE", "g7", "g7"),
        ("import-in", vault, "UTILITY", source, "Guide.txt", "Utility documentation"),
    ):
        subprocess.run([vaultctl, *args], check=True, capture_output=True)
    for i in range(9):
        subprocess.run(
            [vaultctl, "board-set", vault, f"DIR{i}", "all", "member"],
            check=True,
            capture_output=True,
        )
    subprocess.run(
        [vaultctl, "import-in", vault, "DIR8", source, "Last.txt", "Last directory guide"],
        check=True,
        capture_output=True,
    )
    for i in range(9):
        subprocess.run(
            [vaultctl, "import-in", vault, "UTILITY", source, f"Extra{i}.txt", "extra"],
            check=True,
            capture_output=True,
        )
    subprocess.run(
        [vaultctl, "import-in", vault, "PRIVATE", source, "Hidden-Extra.txt", "private"],
        check=True,
        capture_output=True,
    )
    password = "services-only-8732"
    body = b"attachment data"
    digest = hashlib.sha256(body).hexdigest()
    board, members = root / "board", root / "members"
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as author,
        closing(Raw(server.port)) as reader,
    ):
        auth(author, "author", create=True, password=password)
        auth(reader, "reader", create=True, password=password)
        article = post(author, "Cover fixture", "Body from cover")
        post(author, "Nested page", "Body from page", article)
        owner = []
        for user, names in (
            ("reader", [f"owned-{i}.bin" for i in range(9)]),
            ("author", ["foreign.bin"]),
        ):
            with closing(MailConnector("127.0.0.1", server.port, user, password)) as client:
                for name in names:
                    fid = client.begin(len(body), digest, name, "")
                    client.write(fid, 0, body)
                    client.finish(fid)
                    if user == "reader":
                        owner.append(fid)
                    else:
                        attachment = fid
        author.send(b"MAIL SEND reader Subject @BOLD@ ${ITEM_ID}\r\n")
        author.expect(b"MAIL EDIT end with . or /CANCEL")
        author.send(f"/ATTACH {attachment}\r\n".encode())
        author.expect(f"MAIL ATTACHMENT {attachment}".encode())
        mail_text = "Body from author @BOLD@ ${ITEM_ID}\r\n" + "".join(
            f"Mail line {line}\r\n" for line in range(1, 19)
        )
        author.send(mail_text.encode() + b".\r\n")
        sent = author.line()
        assert sent.startswith(b"MAIL SENT "), sent
        mid = int(sent.split()[-1])
        send_mail(author, "author", "Owner-only mail", "Unrelated private body")
        assert any(row.startswith(f"MAIL ROW {mid} ".encode()) for row in raw_mail(reader))
        assert len(raw_mail_files(reader)) == len(owner)

    local = root / "local"
    put(
        local,
        "common/en/lists/mail-row.txt",
        "Inbox ${ITEM_ID}: ${ROW_AUTHOR} -> ${ROW_RECIPIENT} ${ITEM_TITLE}\n",
    )
    put(local, "common/en/reader/mail-heading.txt", "Opened mail ${ITEM_ID}\n")
    put(
        local,
        "common/en/lists/attachment-row.txt",
        "Owned ${ITEM_ID} / ${ITEM_SIZE} ${ITEM_TITLE}\n",
    )
    put(local, "common/en/lists/attachments-footer.txt", "Next attachment cursor ${LIST_NEXT}\n")
    put(local, "common/en/lists/directory-row.txt", "Directory ${ITEM_TITLE}\n")
    put(
        local,
        "common/en/lists/file-row.txt",
        "Vault file ${ITEM_ID}: ${ITEM_TITLE} / ${ROW_DESCRIPTION}\n",
    )
    put(
        local,
        "ui/wani-bbs/en/lists/articles-heading.txt",
        "@IF HAS_LIST_PARENT@Pages for ${LIST_PARENT}@ELSE@Notebook index@ENDIF@\n",
    )
    put(
        local,
        "ui/wani-bbs/en/lists/article-row.txt",
        "@IF HAS_LIST_PARENT@Position ${ROW_NUMBER} / @ENDIF@Article ${ITEM_ID}: ${ITEM_TITLE}\n",
    )
    put(local, "ui/wani-bbs/en/reader/index-end.txt", "End of selection\n")
    put(
        local,
        "ui/wani-bbs/en/reader/article-heading.txt",
        "@IF IS_FLAT@Flat@ELSE@@IF IS_PAGES@Page@ELSE@Cover@ENDIF@@ENDIF@ ${ITEM_ID} ${ITEM_TITLE}\n",
    )
    put(local, "common/en/files/detail.txt", "Detail ${ITEM_ID}: ${ROW_DESCRIPTION}\n")
    put(local, "ui/rtbbs/en/lists/mail-row.txt", "RT mail ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/reader/mail-heading.txt", "RT opened ${ITEM_ID}\n")
    put(local, "ui/rtbbs/en/reader/mail-attachment.txt", "Delivered ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/lists/attachment-row.txt", "RT owned ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/lists/file-row.txt", "RT file ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/lists/directory-row.txt", "RT child ${ROW_NUMBER}: ${ITEM_TITLE}\n")
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
    ]
    for profile, gate, main in (
        ("rtbbs", b"] > ", b"] > "),
        ("mmm", b"LOGIN>> ", b"MAIN>> "),
        ("wani-bbs", b"Login> ", b"/> "),
        ("wwiv", b"WWIV Login: ", b"[1][General]: "),
    ):
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    vault=vault,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=[*options, "--ui-default", profile, "--ui-allow", profile],
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until(gate)
            client.cmd("LOGIN reader", b"> " if profile == "rtbbs" else b"Password> ")
            client.cmd(password, main)
            if profile == "rtbbs":
                mail = b"Mail (L list/N date/T newest/E send/R reply/K delete/number/+/0 exit)> "
                vault_menu = b"DIR/CD/number select/+/0 parent] > "
                inbox = client.cmd("MAIL", mail)
                assert (
                    f"RT mail {mid}: Subject @BOLD@ ${{ITEM_ID}}".encode() in inbox
                    and b"Owner-only mail" not in inbox
                ), inbox
                opened = client.cmd(f"READ {mid}", mail)
                assert (
                    f"RT opened {mid}".encode() in opened
                    and b"Body from author @BOLD@ ${ITEM_ID}" in opened
                    and b"End mail" in opened
                ), opened
                assert f"Delivered {attachment}: foreign.bin".encode() in opened, opened
                files = client.cmd("FILES", mail)
                assert (
                    len(re.findall(rb"(?m)^RT owned ", files)) == 8 and b"foreign.bin" not in files
                ), files
                cursor = re.search(rb"Next: MAIL FILES (\d+)", files)
                assert cursor and int(cursor[1]), files
                tail = client.cmd(b"FILES " + cursor[1], mail)
                assert (
                    f"RT owned {owner[-1]}: owned-8.bin".encode() in tail
                    and b"Next: MAIL FILES 0" in tail
                ), tail
                client.cmd("0", main)
                resize(client, 80, 12)
                client.cmd("PAGER ON", main)
                first_page = client.cmd(f"MAIL READ {mid}", b"[Enter/Q/OFF]> ")
                assert (
                    f"RT opened {mid}".encode() in first_page and b"Mail line 18" not in first_page
                ), first_page
                remaining = client.cmd("OFF", mail)
                assert b"Mail line 18" in remaining and b"End mail" in remaining, remaining
                client.cmd("0", main)
                client.cmd("PAGER OFF", main)
                resize(client, 80, 24)
                prompt = client.cmd("VAULT", vault_menu)
                assert (
                    b"Vault (L list/U upload/D download/" in prompt
                    and b"B batch/N date/I info/" in prompt
                ), prompt
                first = client.cmd("FILESEARCH Extra", vault_menu)
                assert first.count(b"RT file ") == 8 and b"Vault search: Extra" in first, first
                second = client.cmd("+", vault_menu)
                assert (
                    b"Vault search: Extra" in second
                    and b"Extra8.txt" in second
                    and b"Hidden-Extra.txt" not in first + second
                ), second
                detail = client.cmd("FILE 1", vault_menu)
                assert (
                    b"Utility documentation" in detail
                    and hashlib.sha256(source.read_bytes()).hexdigest().encode() in detail
                ), detail
                # Opening a detail must not replace the search or consume its next page.
                again = client.cmd("FILESEARCH Extra", vault_menu)
                assert again.count(b"RT file ") == 8, again
                assert b"Utility documentation" in client.cmd("FILE 1", vault_menu)
                resumed = client.cmd("+", vault_menu)
                assert (
                    b"Vault search: Extra" in resumed
                    and b"Extra8.txt" in resumed
                    and b"Hidden-Extra.txt" not in resumed
                    and resumed.count(b"RT file ") == second.count(b"RT file ")
                ), resumed
                dirs = client.cmd("DIR", vault_menu)
                selection = re.search(rb"(?m)^RT child (\d+): UTILITY", dirs)
                assert selection and b"PRIVATE" not in dirs, dirs
                client.cmd(selection[1], vault_menu)
                scope = client.cmd("L", vault_menu)
                assert (
                    b"Category: UTILITY" in scope
                    and b"Guide.txt" in scope
                    and b"Last.txt" not in scope
                ), scope
            elif profile == "mmm":
                mail, filer = b"MAIL>> ", b"FILER>> "
                inbox = client.cmd("mail", mail)
                assert (
                    f"Inbox {mid}: author -> reader Subject @BOLD@ ${{ITEM_ID}}".encode() in inbox
                ), inbox
                assert b"Owner-only mail" not in inbox and b"\x1b" not in inbox, inbox
                opened = client.cmd(f"read {mid}", mail)
                assert f"Opened mail {mid}".encode() in opened and b"Body from author" in opened, (
                    opened
                )
                files = client.cmd("files", mail)
                assert (
                    len(re.findall(rb"(?m)^Owned ", files)) == 8 and b"foreign.bin" not in files
                ), files
                cursor = re.search(rb"Next attachment cursor (\d+)", files)
                assert cursor, files
                last = client.cmd(b"files " + cursor[1], mail)
                assert f"Owned {owner[-1]} / {len(body)} owned-8.bin".encode() in last, last
                assert b"foreign.bin" not in last and b"Next attachment cursor" not in last, last
                client.cmd(".", main)
                client.cmd("filer", filer)
                dirs = client.cmd("dirs", filer)
                assert len(re.findall(rb"(?m)^Directory ", dirs)) == 10, dirs
                assert b"Directory UTILITY" in dirs and b"PRIVATE" not in dirs, dirs
                client.cmd("cd UTILITY", filer)
                listing = client.cmd("list", filer)
                assert b"Vault file 1: Guide.txt / Utility documentation" in listing, listing
                assert b"Detail 1: Utility documentation" in client.cmd("info 1", filer)
            elif profile == "wani-bbs":
                client.cmd("b General", b"/board/1> ")
                index = client.cmd("l", b"/board/1 index> ")
                assert (
                    b"Notebook index" in index
                    and f"Article {article}: Cover fixture".encode() in index
                ), index
                cover = client.cmd(str(article), b"/board/1 read> ")
                assert (
                    f"Cover {article} Cover fixture".encode() in cover
                    and b"Body from cover" in cover
                ), cover
                pages = client.cmd(".", b"/board/1 pages> ")
                assert (
                    f"Pages for {article}".encode() in pages
                    and b"Position 1 / Article 2: Nested page" in pages
                ), pages
                assert b"End of selection" in client.cmd("more", b"/board/1 pages> ")
                page = client.cmd("1", b"/board/1 read> ")
                assert b"Page 2 Nested page" in page and b"Body from page" in page, page
            else:
                pds = b"(0)-(/): "
                client.cmd("T", pds)
                dirs = client.cmd("*", pds)
                assert b"WWIV | PDS directories" in dirs and b"PRIVATE" not in dirs, dirs
                assert b"MORE  Next directories" in dirs, dirs
                more = client.cmd("MORE", pds)
                number = re.search(rb"(?m)^ *(\d+) : DIR8", more)
                assert number and int(number[1]) > 8 and b"PRIVATE" not in more, more
                selected = b"(" + number[1] + b")-(DIR8): "
                client.cmd(number[1], selected)
                listing = client.cmd("L", selected)
                assert (
                    b"WWIV | PDS files" in listing
                    and b"Last.txt" in listing
                    and b"Last directory guide" in listing
                ), listing


def check_rtbbs_audit_and_scan(runtime, root):
    board, members, admins = (root / name for name in ("board", "members", "admins"))
    vault, source = root / "vault", root / "payload"
    source.write_bytes(b"catalog fixture\n")
    vaultctl = Path(runtime).with_name("vaultctl")
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    subprocess.run(
        [vaultctl, "board-set", vault, "-", "all", "member"], check=True, capture_output=True
    )
    for i in range(11):
        path = f"BOX{i}"
        access = "g7" if i == 10 else "all"
        subprocess.run(
            [vaultctl, "board-set", vault, path, access, "member"], check=True, capture_output=True
        )
        subprocess.run(
            [vaultctl, "import-in", vault, path, source, f"box-{i}.txt", "fixture"],
            check=True,
            capture_output=True,
        )
    password = "rtbbs-lists-only-7742"
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("owner", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)
    put(root, "admins", "1\n")
    with (
        closing(Server(runtime, board, members=members, admins=admins, vault=vault)) as server,
        closing(Raw(server.port)) as admin,
        closing(Raw(server.port)) as reader,
    ):
        auth(admin, "owner", password=password)
        auth(reader, "reader", password=password)
        send_mail(admin, "owner", "hidden before", "first private body")
        first_id = send_mail(admin, "reader", "first visible", "scan body one")
        send_mail(admin, "owner", "hidden between", "second private body")
        last_id = send_mail(admin, "reader", "second visible", "scan body two")
        send_mail(admin, "owner", "hidden after", "third private body")
        admin.send(b"FILEDESC 1 Audit fixture confidential description\r\n")
        admin.expect(b"FILE EDITED 1")
        admin.send(b"FILECATEGORY 1 BOX1\r\n")
        admin.expect(b"FILE CATEGORY 1")
        reader.send(b"FILEAUDIT\r\n")
        reader.expect(b"ERR vault denied")
        admin.send(b"FILEAUDIT\r\n")
        admin.expect(b"FILEAUDIT")
        row = admin.line()
        assert row.startswith(b"VEVENT ") and b"Audit event" not in row, row

    local = root / "local"
    directory = "ui/rtbbs/en"
    put(local, f"{directory}/lists/file-boards-row.txt", "Board ${ITEM_TITLE}\n")
    put(
        local,
        f"{directory}/lists/file-categories-row.txt",
        "Category ${ITEM_TITLE}: ${ROW_FILE_COUNT}\n",
    )
    put(
        local,
        f"{directory}/lists/file-audit-row.txt",
        "Audit event ${ROW_NUMBER} ${ROW_ACTION_LABEL} [${ROW_BEFORE} -> ${ROW_AFTER}]\n",
    )
    put(local, f"{directory}/reader/mail-heading.txt", "Scan mail ${ITEM_ID} ${ITEM_TITLE}\n")
    put(
        local,
        f"{directory}/messages.txt",
        "GUIDE_RT_SCAN_STOP=Custom scan stop\nGUIDE_RT_NO_PAGE=Custom final page\n"
        "GUIDE_RT_HISTORY_VCATEGORY=Moved\nGUIDE_RT_HISTORY_VEDIT=Edited\nGUIDE_RT_HISTORY_EMPTY=unset\n",
    )
    put(local, f"{directory}/reader/mail-scan-end.txt", "Scan finished by template\n")
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                vault=vault,
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as reader,
        closing(Client(server.port)) as admin,
    ):
        # Finish negotiation on both peers before starting a secret dialogue.
        for client in (reader, admin):
            client.until()
        for client, user in ((reader, "reader"), (admin, "owner")):
            client.cmd("LOGIN " + user, b"Password (8-128 bytes)> ")
            previous = client.sock.gettimeout()
            try:
                client.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 10))
                result = client.cmd(password)
            except TimeoutError:
                raise AssertionError(
                    f"audit login timeout, received={len(client.buf)}, state={client.state}"
                ) from None
            finally:
                client.sock.settimeout(previous)
            assert b"[" + user.encode() + b" | " in result and password.encode() not in client.wire
        mail = b"Mail (L list/N date/T newest/E send/R reply/K delete/number/+/0 exit)> "
        first = reader.cmd("MAIL SCAN ASC", mail)
        assert (
            f"Scan mail {first_id} first visible".encode() in first and b"scan body one" in first
        ), first
        assert b"Custom scan stop" in reader.cmd("STOP", mail)
        reader.cmd("MAIL SCAN ASC", mail)
        repeat = reader.cmd("L", mail)
        assert f"Scan mail {first_id} first visible".encode() in repeat, repeat
        second = reader.cmd("CONTINUE", mail)
        assert (
            f"Scan mail {last_id} second visible".encode() in second and b"scan body two" in second
        ), second
        end = reader.cmd("CONTINUE", mail)
        assert (
            b"Scan finished by template" in end
            and b"private body" not in first + repeat + second + end
        ), end
        reader.cmd("MAIL SCAN DESC", mail)
        automatic = reader.cmd("F", mail)
        assert f"Scan mail {first_id} first visible".encode() in automatic, automatic
        assert b"Scan finished by template" in automatic and b"private body" not in automatic, (
            automatic
        )
        reader.cmd("0")
        boards = reader.cmd("FILEBOARDS") + reader.cmd("+")
        assert (
            b"Board BOX0" in boards and b"Board BOX9" in boards and b"Board BOX10" not in boards
        ), boards
        assert b"Custom final page" in reader.cmd("+")
        categories = reader.cmd("FILECATEGORIES") + reader.cmd("+")
        assert b"Category BOX1: 2" in categories and b"Category BOX9: 1" in categories, categories
        assert b"Category BOX10:" not in categories, categories
        denied = reader.cmd("FILEAUDIT")
        assert (
            b"Audit event" not in denied
            and b"You do not have permission for this vault operation." in denied
        ), denied
        report = admin.cmd("FILEAUDIT")
        ids = re.findall(rb"(?m)^Audit event (\d+) ", report)
        assert ids, report
        following = admin.cmd("+")
        next_ids = re.findall(rb"(?m)^Audit event (\d+) ", following)
        assert next_ids and not set(ids).intersection(next_ids), (report, following)
        report += following
        for _ in range(6):
            if b"Moved [BOX0 -> BOX1]" in report and b"Edited [unset -> unset]" in report:
                break
            report += admin.cmd("+")
        assert b"Moved [BOX0 -> BOX1]" in report and b"Edited [unset -> unset]" in report, report
        assert b"confidential description" not in report, report


def check_admin_display(runtime, root):
    board, members, admins = (root / name for name in ("board", "members", "admins"))
    vault, source = root / "vault", root / "payload"
    source.write_bytes(b"vault menu fixture\n")
    vaultctl = Path(runtime).with_name("vaultctl")
    for args in (
        ("init", vault),
        ("board-set", vault, "-", "all", "member"),
        ("import-in", vault, "-", source, "vault-menu.txt", "old description"),
    ):
        subprocess.run([vaultctl, *args], check=True, capture_output=True)
    password = "rtbbs-admin-display-7401"
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("sysmenu", "viewer"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)
                if name == "sysmenu":
                    article = post(
                        client, "Moderation fixture", "This article must survive cancellation."
                    )
    put(root, "admins", "1\n")

    local = root / "local"
    prefix = "ui/rtbbs/en"
    put(local, f"{prefix}/lists/admin-connections-heading.txt", "Active circuits\n")
    put(
        local,
        f"{prefix}/lists/admin-connection-row.txt",
        "Circuit ${ADMIN_CONNECTION_ID} ${ADMIN_CONNECTION_LOGIN} ${ADMIN_CONNECTION_TRANSPORT}\n",
    )
    put(local, f"{prefix}/lists/admin-connections-footer.txt", "End circuits\n")
    put(local, f"{prefix}/menus/file-board-guide-edit.txt", "Local board guide editor\n")
    put(local, f"{prefix}/help/admin-connections.txt", "Local connection help\n")
    put(local, f"{prefix}/help/admin-files.txt", "Local vault administrator help\n")
    put(local, f"{prefix}/menus/admin-disconnect-confirm.txt", "Confirm circuit ${ADMIN_TARGET}\n")
    put(
        local,
        f"{prefix}/menus/admin-shutdown-confirm.txt",
        "Confirm shutdown with SHUTDOWN NOW CONFIRM\n",
    )
    put(local, f"{prefix}/menus/article-edit.txt", "Edit article #${ITEM_ID}> ")
    put(local, f"{prefix}/menus/article-title.txt", "Title for #${ITEM_ID}> ")
    put(local, f"{prefix}/menus/article-owner.txt", "Author for #${ITEM_ID}> ")
    put(local, f"{prefix}/menus/article-withdraw.txt", "Withdraw #${ITEM_ID}> ")
    put(
        local,
        f"{prefix}/menus/admin-control-result.txt",
        "@IF ADMIN_DISCONNECTED@Circuit ${ADMIN_TARGET} disconnected\n@ENDIF@"
        "@IF ADMIN_SHUTDOWN_SCHEDULED@Shutdown armed ${ADMIN_TARGET}\n@ENDIF@"
        "@IF ADMIN_SHUTDOWN_CANCELLED@Shutdown cleared\n@ENDIF@",
    )
    put(
        local,
        f"{prefix}/menus/vault-board-settings.txt",
        "Local board ${VAULT_BOARD_PATH}: ${VAULT_BOARD_READ} ${VAULT_BOARD_UPLOAD}\nName ${VAULT_BOARD_NAME}\n",
    )
    put(
        local,
        f"{prefix}/menus/vault-board-options.txt",
        "Local board order ${VAULT_BOARD_ORDER}, keep ${VAULT_BOARD_KEEP}\n",
    )
    put(
        local,
        f"{prefix}/messages.txt",
        "GUIDE_RT_GATHER_EDIT=Fixture Gather edit\nGUIDE_RT_GATHER_INVALID=Fixture invalid line\n"
        "GUIDE_RT_FILE_TEXT_HEADING=Preview ${ITEM_ID} from ${ROW_NUMBER}\n"
        "GUIDE_RT_FILE_DESCRIPTION=Edited fixture ${ITEM_ID}\n"
        "GUIDE_RT_SIGOP_ROW=Assignment ${ITEM_ID}/${ROW_PARENT_ID}\n"
        "GUIDE_RT_ERR_VAULT_SYNTAX=Fixture vault syntax\n",
    )
    put(local, f"{prefix}/reports/member-row.txt", "Member fixture ${ITEM_ID}/${ROW_AUTHOR}\n")
    put(local, f"{prefix}/reports/audit-row.txt", "Audit fixture ${ROW_NUMBER}/${ROW_AUTHOR}\n")
    put(local, f"{prefix}/menus/vault-board-updated.txt", "Local board saved\n")
    put(local, f"{prefix}/menus/vault-new-password.txt", "@CLEAR@Choose a vault password\n")
    put(local, f"{prefix}/menus/vault-password.txt", "Enter the vault password\n")
    put(local, f"{prefix}/menus/transfer-zmodem-ready.txt", "@CLEAR@Local transfer ready\n")
    helper = root / "transfer-helper"
    put(root, helper.name, "#!/bin/sh\nexec sleep 30\n")
    helper.chmod(0o700)
    put(local, f"{prefix}/lists/batch-status.txt", "Queue size ${LIST_ROW_COUNT} (${LIST_QUERY})\n")
    put(
        local,
        f"{prefix}/lists/batch-status-row.txt",
        "${ITEM_ID}@IF ROW_TRANSFER_DONE@ confirmed@ELSE@ pending@ENDIF@\n",
    )
    prompts = {
        "file-action": b"File actions > ",
        "file-description": b"Edit description > ",
        "file-delete": b"Confirm file removal > ",
        "file-batch": b"Batch actions > ",
        "batch-file-id": b"Choose file ID > ",
        "batch-match": b"Choose pattern > ",
        "batch-clear": b"Confirm batch clear > ",
        "batch-copy": b"Copy board > ",
        "vault-prompt": b"Local vault > ",
        "vault-date": b"Choose local date > ",
        "vault-download": b"Choose download > ",
        "vault-upload": b"Describe upload > ",
        "transfer-protocol": b"Choose protocol > ",
        "transfer-filename": b"Upload name > ",
        "transfer-size": b"Upload size > ",
    }
    for name, prompt in prompts.items():
        put(local, f"{prefix}/menus/{name}.txt", prompt)
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local), "--display-ansi"]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                vault=vault,
                telnet=True,
                menu=True,
                language="en",
                zhelper=helper,
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as admin,
        closing(Client(server.port)) as member,
        closing(Client(server.port)) as raw,
    ):
        for client, name in ((admin, "sysmenu"), (member, "viewer")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(password)
        confirmations = (
            ("BOARDDELETE 1", "BOARDDELETE 1 CONFIRM"),
            ("BOARDDELETEALL 1", "BOARDDELETEALL 1 CASCADE CONFIRM"),
            ("DELETEUSER 2", "DELETEUSER 2 CONFIRM"),
            ("REJECT 2", "REJECT 2 CONFIRM"),
            ("DELETEAPPLICATION 2", "DELETEAPPLICATION 2 CONFIRM"),
        )
        for command, expected in confirmations:
            assert expected.encode() in admin.cmd(command)
            assert expected.encode() not in member.cmd(command)
        assert b"RETIRE CONFIRM" in member.cmd("RETIRE")
        assert b"PONG" in member.cmd("PING")
        assert b"Moderation fixture" in admin.cmd(f"READ {article}")
        admin.cmd("E", f"Edit article #{article}> ".encode())
        admin.cmd("1", f"Author for #{article}> ".encode())
        admin.cmd("/CANCEL")
        admin.cmd("E", f"Edit article #{article}> ".encode())
        admin.cmd("2", f"Title for #{article}> ".encode())
        admin.cmd("/CANCEL")
        admin.cmd("K", f"Withdraw #{article}> ".encode())
        admin.cmd("N")
        assert b"Moderation fixture" in admin.cmd(f"READ {article}")
        admin.cmd("MENU")
        assert b"Fixture Gather edit" in admin.cmd("GATHER", b"Gather > ")
        assert b"Fixture invalid line" in admin.cmd("a" * 71, b"Gather > ")
        admin.cmd("/CANCEL")
        assert b"Fixture vault syntax" in admin.cmd("FILEDELETE x")
        assert b"Member fixture 2/viewer" in admin.cmd("MEMBER 2")
        assert b"Member fixture 2/viewer" in admin.cmd("MEMBERS")
        assert b"Assignment 1/0" in admin.cmd("SIGOPS")
        assert b"Assignment " not in member.cmd("SIGOPS")
        admin.cmd(f"HIDE {article}")
        assert b"/sysmenu" in admin.cmd("AUDIT")
        assert b"Audit fixture" not in member.cmd("AUDIT")
        admin.cmd(f"RESTORE {article}")
        admin.cmd("MENU")
        report = admin.cmd("CONNECTIONS")
        assert b"Active circuits\r\n" in report and b"End circuits\r\n" in report, report
        assert b" viewer TELNET\r\n" in report and b" sysmenu TELNET\r\n" in report, report
        target = int(re.search(rb"Circuit (\d+) viewer TELNET\r\n", report)[1])
        assert b"Local connection help" in admin.cmd("HELP ADMINCONNECTIONS")
        assert b"Local vault administrator help" in admin.cmd("HELP ADMINFILES")
        assert f"Confirm circuit {target}\r\n".encode() in admin.cmd(f"DISCONNECT {target}")
        assert b"Confirm shutdown with SHUTDOWN NOW CONFIRM" in admin.cmd("SHUTDOWN NOW")
        assert b"PONG" in member.cmd("PING")
        assert b"Confirm circuit" not in member.cmd(f"DISCONNECT {target}")
        assert b"Confirm shutdown" not in member.cmd("SHUTDOWN NOW")
        assert b"Local connection help" not in member.cmd("HELP ADMINCONNECTIONS")
        admin.cmd("SHUTDOWN 90 display-test", b"Shutdown armed 90\r\n")
        admin.until()
        admin.cmd("SHUTDOWN CANCEL", b"Shutdown cleared\r\n")
        admin.until()
        denied = member.cmd("CONNECTIONS")
        assert b"Administrator privileges are required." in denied and b"Circuit " not in denied, (
            denied
        )
        raw.until()
        raw.cmd("RAW", b"RAW\r\n")
        raw.cmd("LOGIN sysmenu", b"PASSWORD\r\n")
        raw.cmd(password, b"LOGGED IN sysmenu\r\n")
        report = raw.cmd("CONNECTIONS", b"END CONNECTIONS\r\n")
        assert b"CONNECTIONS\r\nCONNECTION " in report and b"Active circuits" not in report, report

        assert b"ERR command" in raw.cmd(f"DISCONNECT {target}", b"ERR command\r\n")
        assert b"ERR command" in raw.cmd("SHUTDOWN NOW", b"ERR command\r\n")
        for command, _ in confirmations:
            assert b"ERR command" in raw.cmd(command, b"ERR command\r\n")
        assert b"ERR command" in raw.cmd("RETIRE", b"ERR command\r\n")
        assert b"Local board saved" in admin.cmd("FILEBOARDOPTIONS -|BOARD 7 13")
        assert b"Local board saved" in admin.cmd("FILEBOARDNAME -|Literal ${USER_NAME}")
        settings = admin.cmd("FILEBOARDINFO -")
        assert b"Local board -: all member\r\n" in settings, settings
        assert (
            b"Name Literal ${USER_NAME}\r\n" in settings
            and b"Local board order 7, keep 13" in settings
        ), settings
        setting = raw.cmd("FILEBOARDINFO -", b"END FILEBOARD\r\n")
        assert b"FILEBOARDSETTING -|all|member\r\n" in setting
        assert b"OPTIONS BOARD 7 13 PASSWORD OFF" in setting and b"Local board " not in setting, (
            setting
        )
        password_screen = admin.cmd("FILEBOARDPASS -", b"Choose a vault password\r\n")
        assert b"\x1b[2J" not in password_screen
        admin.cmd("/CANCEL")
        admin.cmd("FILEUNLOCK -", b"Enter the vault password\r\n")
        admin.cmd("/CANCEL")

        guide = admin.cmd("FILEINFOEDIT -", b"Body > ")
        assert b"Local board guide editor\r\n" in guide, guide
        admin.cmd("/CANCEL")
        vault_prompt = prompts["vault-prompt"]
        batch = prompts["file-batch"]
        action = prompts["file-action"]
        admin.cmd("VAULT", vault_prompt)
        assert b"Local board order 7, keep 13" in admin.cmd("I", vault_prompt)
        admin.cmd("N", prompts["vault-date"])
        admin.cmd("/CANCEL", vault_prompt)
        admin.cmd("D", prompts["vault-download"])
        admin.cmd("/CANCEL", vault_prompt)
        admin.cmd("U", prompts["transfer-protocol"])
        admin.cmd("junk", prompts["transfer-protocol"])
        admin.cmd("2", prompts["vault-upload"])
        admin.cmd("description", prompts["transfer-filename"])
        admin.cmd("fixture.txt", prompts["transfer-size"])
        admin.cmd("/CANCEL", vault_prompt)
        admin.cmd("1", action)
        admin.cmd("K", prompts["file-delete"])
        admin.cmd("n", action)
        admin.cmd("E", prompts["file-description"])
        assert b"Edited fixture 1" in admin.cmd("replacement description", action)
        admin.cmd("0", vault_prompt)
        admin.cmd("B", batch)
        admin.cmd("1", prompts["batch-file-id"])
        status = admin.cmd("1", batch)
        assert b"Queue size 1 (1)\r\n" in status and b"1 pending\r\n" in status, status
        admin.cmd("C", prompts["batch-clear"])
        admin.cmd("n", batch)
        admin.cmd("2", prompts["batch-file-id"])
        admin.cmd("1", batch)
        admin.cmd("3", prompts["batch-match"])
        admin.cmd("*.txt", batch)
        admin.cmd("M", prompts["batch-copy"])
        admin.cmd("/CANCEL", vault_prompt)
        detail = raw.cmd("FILE 1", b"replacement description")
        assert b"vault-menu.txt" in detail, detail
        admin.cmd("0")
        admin.cmd("FILEASCII 1 ON")
        preview = admin.cmd("FILETYPE 1 6")
        assert b"Preview 1 from 6\r\nmenu fixture" in preview, preview
        confirmed = admin.cmd(f"DISCONNECT {target} CONFIRM")
        assert f"Circuit {target} disconnected\r\n".encode() in confirmed, confirmed
        while member.sock.recv(4096):
            pass
        transfer = admin.cmd("ZUPLOAD", b"Local transfer ready\r\n")
        assert b"\x1b[2J" not in transfer, transfer

    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                vault=vault,
                telnet=True,
                menu=True,
                language="ja",
                options=["--display-dir", str(defaults)],
            )
        ) as server,
        closing(Client(server.port)) as admin,
    ):
        admin.until()
        admin.cmd("LOGIN sysmenu", b"> ")
        admin.cmd(password)
        admin.cmd("LANG ja")
        vault_menu = admin.cmd("VAULT", b" > ")
        assert "保管庫".encode() in vault_menu, vault_menu
        menu = admin.cmd("B", b" > ")
        assert "BATCH 1:追加".encode() in menu, menu


def check_themes_and_submenus(runtime, root):
    notes, members, admins = (root / name for name in ("notes", "members", "admins"))
    password = "display-theme-fixture-4169"
    with closing(Server(runtime, notes, members=members)) as server:
        for name in ("operator", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)
                if name == "operator":
                    post(client, "News fixture", "News body")
    put(root, admins.name, "1\n")

    local = root / "local"
    put(local, "themes/default/palette.txt", "TITLE=35\n")
    put(local, "themes/contrast/palette.txt", "TITLE=92\n")
    put(local, "languages.txt", "de-AT\n")
    put(
        local,
        "common/de/messages.txt",
        "LANGUAGE_CHANGED=Locale ${LANGUAGE}\nLANGUAGE_SAVED=Saved locale ${SAVED_LANGUAGE}\n"
        "ERROR_ADMIN=Administrator access denied by Core\nTHEME_SELECTED=Palette ${THEME}\n",
    )
    put(
        local,
        "ui/rtbbs/en/menus/main.txt",
        "@STYLE TITLE@Styled main@RESET@ @FG:RED@Literal red@RESET@\n",
    )
    put(
        local,
        "ui/rtbbs/de/menus/main.txt",
        "@STYLE TITLE@Deutsches Menue@RESET@ @FG:RED@Literal red@RESET@\n",
    )
    for topic in ("members", "boards", "storage"):
        put(local, f"ui/rtbbs/en/help/admin-{topic}.txt", f"Operator help {topic}\n")
    put(local, "ui/wani-bbs/en/help/traversal.txt", "Local traversal instructions\n")
    put(local, "ui/wani-bbs/en/help/topic.txt", "Local topic help\n")
    put(local, "ui/wani-bbs/en/menus/topic-text.txt", "Local topic text> ")
    put(local, "ui/wani-bbs/en/lists/topic-row.txt", "Notice ${ITEM_ID}: ${ROW_AUTHOR}\n")
    put(
        local,
        "ui/vs/en/reader/article-header.txt",
        "Article fixture #${ITEM_ID} by ${ROW_AUTHOR}\n",
    )
    put(local, "ui/vs/en/notices/news-pointer.txt", "Pointer fixture ${SEQUENCE_AT}\n")
    put(
        local,
        "ui/vs/en/menus/news-reader.txt",
        "Local news @IF NEWS_SELECT_BOARD@board@ELSE@reader@ENDIF@\n"
        "@IF NEWS_CAN_RESPOND@Local response options\n@ENDIF@",
    )
    put(
        local,
        "ui/vs/en/notices/scan-start.txt",
        "@IF SCAN_AUTOMATIC@Continuous@ELSE@Manual@ENDIF@ fixture: ${CURRENT_BOARD}\n",
    )
    put(
        local,
        "ui/vs/en/menus/news-order.txt",
        "@IF IS_RELATED@Related news@ELSE@Numbered news@ENDIF@\n",
    )
    put(
        local,
        "ui/mmm/en/menus/management.txt",
        "Local management\n@IF IS_ADMIN@Local member administration\n@ENDIF@",
    )
    put(
        local,
        "ui/vs/en/menus/news-pointer.txt",
        "Local pointer @IF READ_HAS_SCOPE@#${READ_SCOPE_BOARD}@ELSE@all boards@ENDIF@\n",
    )
    for resource, prompt in (
        ("read-start-prompt", "Local read ID> "),
        ("reader-prompt", "Local article> "),
        ("editor-prompt", "Local editor> "),
        ("editor-confirm-prompt", "Local submit> "),
    ):
        put(local, f"ui/vs/en/menus/{resource}.txt", prompt)
    put(local, "ui/vs/en/menus/editor.txt", "Local editor commands\n")
    put(local, "ui/vs/en/menus/editor-confirm.txt", "Local edit confirmation\n")
    base = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    options = [
        *base,
        "--display-ansi",
        "--display-theme",
        "contrast",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,wani-bbs,vs",
    ]
    with (
        closing(
            Server(
                runtime,
                notes,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as admin,
        closing(Client(server.port)) as reader,
    ):
        for client, name in ((admin, "operator"), (reader, "reader")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(password)
        menu = admin.cmd("MENU")
        assert b"\x1b[92mStyled main\x1b[0m" in menu and b"\x1b[31mLiteral red\x1b[0m" in menu, menu
        assert b"THEME LIST default contrast monochrome" in admin.cmd("THEME LIST")
        assert b"THEME LIST default contrast monochrome" in admin.cmd("ThEmE   LIST")
        assert b"UTF-8" in admin.cmd("ChArSeT   LIST")
        assert b"THEME LIST default contrast monochrome" not in admin.cmd("THEMES LIST")
        for topic in ("members", "boards", "storage"):
            assert f"Operator help {topic}\r\n".encode() in admin.cmd("HELP ADMIN" + topic.upper())
        assert b"Operator help" not in reader.cmd("HELP ADMINMEMBERS")
        assert b"Locale de-AT" in reader.cmd("LANG de-AT")
        assert b"Administrator access denied by Core" in reader.cmd("HELP ADMINMEMBERS")
        assert b"Saved locale de-AT" in reader.cmd("LANG SAVE")
        assert b"Palette monochrome" in reader.cmd("THEME monochrome")
        menu = reader.cmd("MENU")
        assert b"Deutsches Menue" in menu and b"Literal red" in menu and b"\x1b[" not in menu, menu
        assert b"UTF-8" in reader.cmd("CHARSET")
        assert b"Unsupported theme" in reader.cmd("THEME ../contrast")
        assert b"Palette monochrome" in reader.cmd("THEME")
        assert b"Palette default" in reader.cmd("THEME default")
        assert b"Palette monochrome" in reader.cmd("tHeMe   monochrome")
        assert b"Palette default" in reader.cmd("theme default")
        menu = reader.cmd("MENU")
        assert b"\x1b[35mDeutsches Menue\x1b[0m" in menu, menu
        assert b"\x1b[92mStyled main\x1b[0m" in admin.cmd("MENU")

        admin.cmd("UI mmm", b"UI preference saved.")
        admin.until(b"MAIN>> ")
        rejected = admin.cmd("LN MANAGE extra", b"MAIN>> ")
        assert (
            b"Local management" not in rejected and b"Local member administration" not in rejected
        )
        admin_view = admin.cmd("LN MANAGE", b"MANAGE>> ")
        assert b"Local management" in admin_view and b"Local member administration" in admin_view, (
            admin_view
        )
        admin.cmd(".", b"MAIN>> ")
        assert b"Local management" in admin.cmd("lN   MaNaGe", b"MANAGE>> ")
        admin.cmd(".", b"MAIN>> ")
        reader.cmd("UI mmm", b"UI preference saved.")
        reader.until(b"MAIN>> ")
        denied = reader.cmd("LN MANAGE", b"MAIN>> ")
        assert b"Local management" not in denied and b"Local member administration" not in denied, (
            denied
        )

        admin.cmd("UI wani-bbs", b"UI preference saved.")
        wani = b"/> "
        moved = admin.until(wani)
        assert b"\x1b[92m" in moved or b"\x1b[92m" in admin.cmd("?", wani)
        assert b"Local traversal instructions" in admin.cmd("help read", wani)
        assert b"Local topic help" in admin.cmd("help topic", wani)
        admin.cmd("topic -w", b"Local topic text> ")
        admin.cmd("THEME monochrome", wani)
        display = admin.cmd("topic all", wani)
        assert (
            b"Notice " in display and b"operator" in display and b"THEME monochrome" in display
        ), display
        assert b"THEME contrast" in admin.cmd("THEME", wani)

        admin.cmd("UI vs", b"UI preference saved.")
        main = b"VS> "
        admin.until(main)
        # VS keeps the active timestamp second outside the news snapshot.
        time.sleep(1)
        start = admin.cmd("N", b"News board> ")
        assert b"Manual fixture: " in start, start
        assert (
            b"Local news board" in start
            and b"Numbered news" in start
            and b"Local response options" not in start
        ), start
        opened = admin.cmd("", b"News> ")
        assert b"Article fixture #1 by " in opened and b"News body" in opened, opened
        help_screen = admin.cmd("H", b"News> ")
        assert b"Local news reader" in help_screen and b"Local response options" in help_screen, (
            help_screen
        )
        admin.cmd("Q", main)
        assert b"Local pointer all boards" in admin.cmd("P", b"Pointer> ")
        assert b"Pointer fixture " in admin.cmd("#", b"Pointer> ")
        admin.cmd("Q", main)
        admin.cmd("B #1", b"Message> ")
        assert b"Local pointer #1" in admin.cmd("P", b"Pointer> ")
        admin.cmd("Q", b"Message> ")
        admin.cmd("R", b"Local read ID> ")
        assert b"News body" in admin.cmd("1", b"Local article> ")
        admin.cmd("Q", b"Message> ")
        admin.cmd("D;W;#1;Discarded editor fixture;Y", b"Text> ")
        assert b"Local editor commands" in admin.cmd("/H", b"Text> ")
        assert b"Local edit confirmation" in admin.cmd("//", b"Local submit> ")
        admin.cmd("N", b"Message> ")
        assert b"Discarded editor fixture" not in admin.cmd("L", b"Message> ")

    # With ANSI disabled the same station theme must leave the title readable and plain.
    start = connect(
        runtime, [*base, "--display-theme", "contrast", "--menu", "--telnet", "--lang", "en"]
    )
    assert b"Styled main" in start and b"\x1b[" not in start, start
    invalid = validate(runtime, [*base, "--display-theme", "../default"])
    assert invalid.returncode == 2 and b"invalid --display-theme" in invalid.stderr, invalid
    put(local, "themes/contrast/palette.txt", "TITLE=92\nTITLE=36\n")
    invalid = validate(runtime, base)
    assert invalid.returncode == 2 and b"palette.txt:2: duplicate" in invalid.stderr, invalid
    put(local, "themes/contrast/palette.txt", "TITLE=52\n")
    invalid = validate(runtime, base)
    assert invalid.returncode == 2 and b"palette.txt:1: expected foreground" in invalid.stderr, (
        invalid
    )


def check_saved_theme(runtime, root):
    notes, members = root / "notes", root / "members"
    password = "display-theme-fixture-9682"
    with closing(Server(runtime, notes, members=members)) as server:
        for name in ("palette", "other"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)

    options = ["--display-dir", str(defaults), "--display-ansi", "--display-theme", "contrast"]

    def connect_member(server, name):
        client = Client(server.port)
        try:
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(password)
            return client
        except BaseException:
            client.close()
            raise

    def start():
        return closing(
            Server(
                runtime,
                notes,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        )

    with start() as server:
        with closing(Client(server.port)) as guest:
            guest.until()
            assert b"THEME contrast" in guest.cmd("THEME")
            assert b"Please log in" in guest.cmd("THEME SAVE")
        with closing(connect_member(server, "palette")) as member:
            assert b"THEME monochrome" in member.cmd("THEME monochrome")
            assert b"THEME SAVED monochrome" in member.cmd("THEME SAVE")
            assert b"THEME default" in member.cmd("THEME default")
        with closing(connect_member(server, "other")) as other:
            assert b"THEME contrast" in other.cmd("THEME")

    with start() as server, closing(connect_member(server, "palette")) as member:
        assert b"THEME monochrome" in member.cmd("THEME")
        assert b"\x1b[" not in member.cmd("MENU")
        assert b"THEME RESET contrast" in member.cmd("THEME RESET")
        assert b"\x1b[" in member.cmd("MENU")

    with start() as server, closing(connect_member(server, "palette")) as member:
        assert b"THEME contrast" in member.cmd("THEME")


def check_transfer_notices(runtime, root):
    notes, members, vault = (root / name for name in ("notes", "members", "vault"))
    vaultctl = Path(runtime).with_name("vaultctl")
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    password = "display-transfer-test-5527"
    with (
        closing(Server(runtime, notes, members=members)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "notices", create=True, password=password)

    # Exercise the actual runtime control and Telnet boundaries with synthetic receipts.
    # Byte-for-byte file transfers and real resume state are tested by test-zmodem.
    helper = root / "helper"
    put(
        root,
        helper.name,
        r"""#!/bin/sh
case "$1" in
receive-resume)
    case "$4" in
        *'|missing') reason=NO_PENDING ;;
        *'|mismatch') reason=MISMATCH ;;
        *'|receiver') reason=RECEIVER ;;
        *'|timeout') reason=TIMEOUT ;;
        *) exit 2 ;;
    esac
    printf 'DONE FAIL %s\n' "$reason" >&3 ;;
receive)
    case "$4" in
        unknown) printf 'DONE RECOVER fixture\n' >&3 ;;
        failed) printf 'DONE FAIL\n' >&3 ;;
        *) printf 'FIXTURE-WIRE-DRAINED\r\n'
           printf 'PROGRESS 2147483648 4294967296\nDONE OK 41 4294967296\n' >&3 ;;
    esac ;;
x-receive-in) printf 'DONE OK 42 4294967296\n' >&3 ;;
x-send) printf 'DONE FAIL\n' >&3 ;;
receive-pfile) printf 'PFILE 610d0a\nDONE OK 0 3\n' >&3 ;;
receive-pfile-bin) printf 'PFILE 1b5b324a00ff\nDONE OK 0 6\n' >&3 ;;
send-pfile-bin)
    printf 'NEXT\n' >&3
    read -r data <&3 && test "$data" = 'DATA 1b5b324a00ff' || exit 1
    printf 'NEXT\n' >&3
    read -r end <&3 && test "$end" = END || exit 1
    printf 'DONE OK 0 6\n' >&3 ;;
*) printf 'DONE FAIL\n' >&3 ;;
esac
""",
    )
    helper.chmod(0o700)

    local = root / "local"
    resources = {
        "transfer-progress": "@CLEAR@Publish ${TRANSFER_BYTES}/${TRANSFER_TOTAL_BYTES} at ${TRANSFER_PERCENT}%\n",
        "transfer-received": "@CLEAR@Published ${TRANSFER_NUMBER} bytes=${TRANSFER_BYTES}\n",
        "transfer-resume-no-pending": "Resume fixture missing\n",
        "transfer-resume-mismatch": "Resume fixture mismatch\n",
        "transfer-resume-receiver": "Resume fixture receiver\n",
        "transfer-timeout": "Resume fixture timeout\n",
        "transfer-recovery": "Publication uncertain fixture\n",
        "transfer-failed": "Unconfirmed fixture\n",
        "transfer-protocol-ok": "${TRANSFER_PROTOCOL} receipt ${TRANSFER_NUMBER} / ${TRANSFER_BYTES}\n",
        "transfer-protocol-failed": "${TRANSFER_PROTOCOL} unconfirmed\n",
        "transfer-batch-error": "Local batch guidance\n",
        "transfer-personal-received": "Personal fixture received\n",
    }
    for name, template in resources.items():
        put(local, f"ui/rtbbs/en/notices/{name}.txt", template)
    put(
        local,
        "ui/mmm/en/notices/transfer-personal-received.txt",
        resources["transfer-personal-received"],
    )
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local), "--display-ansi"]
    with (
        closing(
            Server(
                runtime,
                notes,
                members=members,
                vault=vault,
                zhelper=helper,
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        server.expected_errors = [
            "ZMODEM failure: " + reason
            for reason in ("NO_PENDING", "MISMATCH", "RECEIVER", "TIMEOUT")
        ]
        server.expected_errors.append("ZMODEM recovery: fixture")
        client.until()
        client.cmd("LOGIN notices", b"> ")
        client.cmd(password)
        client.cmd("ZUPLOAD complete", b"1 GiB.\r\n")
        screen = client.until()
        assert (
            b"FIXTURE-WIRE-DRAINED\r\nPublish 2147483648/4294967296 at 50%\r\n"
            b"Published 41 bytes=4294967296\r\n"
        ) in screen, screen
        assert b"\x1b[2J" not in screen, screen
        for result in ("missing", "mismatch", "receiver", "timeout"):
            client.cmd(f"ZRESUME -|{result}", b"1 GiB.\r\n")
            screen = client.until()
            assert f"Resume fixture {result}\r\n".encode() in screen, screen
        for reason, expected in (
            ("unknown", b"Publication uncertain fixture"),
            ("failed", b"Unconfirmed fixture"),
        ):
            client.cmd(f"ZUPLOAD {reason}", b"1 GiB.\r\n")
            assert expected in client.until()
        client.cmd("PROTOCOL XMODEM")
        client.cmd("UPLOAD -|fixture.bin|1|receipt", b"selected protocol.\r\n")
        assert b"XMODEM receipt 42 / 4294967296\r\n" in client.until()
        client.cmd("DOWNLOAD 1", b"selected protocol.\r\n")
        assert b"XMODEM unconfirmed\r\n" in client.until()
        assert b"Local batch guidance" in client.cmd("BATCH invalid")
        client.cmd("RAW", b"RAW\r\n")
        legacy = client.cmd("BATCH invalid", b"Maximum 16 files.\r\n")
        assert b"Local batch guidance" not in legacy, legacy

    with (
        closing(
            Server(
                runtime,
                notes,
                members=members,
                vault=vault,
                zhelper=helper,
                telnet=True,
                menu=True,
                language="en",
                options=[
                    *options,
                    "--ui-policy",
                    "FIXED",
                    "--ui-default",
                    "mmm",
                    "--ui-allow",
                    "mmm",
                ],
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until(b"LOGIN>> ")
        client.cmd("LOGIN notices", b"Password> ")
        main = b"MAIN>> "
        client.cmd(password, main)
        client.cmd("pfile -b", b"10240 bytes).\r\n")
        assert b"Personal fixture received\r\n" in client.until(main)
        assert b"a\r\n" in client.cmd("pfile -t", main)
        assert b"Receive with -bin" in client.cmd("pfile -get", main)
        assert b"Binary file." in client.cmd("pfile -bin", main)
        for option in ("-t", "-e"):
            out = client.cmd("pfile " + option, main)
            assert b"Binary file." in out and b"\x1b[2J" not in out
        assert b"Personal file sent." in client.cmd("pfile -get", main)
        client.cmd("pfile -d confirm", main)
        assert b"Receive with -bin" in client.cmd("pfile -get", main)


def check_incoming_telegram(runtime, root):
    from test_erika_k_ui import CALL, login, peer_id

    board, members, local = (root / name for name in ("board", "members", "local"))
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("alice", "bob"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    put(
        local,
        "ui/erika-k/en/notices/incoming-telegram.txt",
        "Delivery #${PEER_CONNECTION:02} from ${PEER_NAME}: ${TELEGRAM_TEXT}@BELL@\n",
    )
    options = [
        "--ui-policy",
        "FIXED",
        "--ui-default",
        "erika-k",
        "--ui-allow",
        "erika-k",
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
    ]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
    ):
        login(alice, "alice")
        login(bob, "bob")
        dest = peer_id(alice.cmd("4", CALL), "bob")
        source = int(peer_id(bob.cmd("4", CALL), "alice"))
        payload = b"@BELL@ ${PEER_NAME}"
        for setting, bell in (("A", b""), ("B", b"\a")):
            bob.cmd(setting, CALL)
            alice.cmd(dest, b"Telegram> ")
            assert b"Telegram delivered" in alice.cmd(payload, CALL)
            expected = f"Delivery #{source:02} from alice: ".encode() + payload + bell + b"\r\n"
            received = bob.until(expected)
            assert received.count(b"\a") == len(bell), received
            bob.until(CALL)
            if not bell:
                time.sleep(0.5)


def check_connection_lists(runtime, root):
    board, members = root / "board", root / "members"
    password = "presence-test-only-8421"
    receiver = "longconnectionname01"
    extras = [f"peer{i}" for i in range(7)]
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("viewer", "refusing", receiver, *extras):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)

    local = root / "local"
    put(local, "ui/rtbbs/en/lists/online-row.txt", "Online ${PEER_LOGIN}: ${PEER_MEMO}\n")
    put(local, "ui/rtbbs/en/lists/online-end.txt", "Online roster finished\n")
    put(local, "ui/rtbbs/en/menus/chat.txt", "Local chat entry\n")
    put(local, "ui/rtbbs/en/menus/chat-prompt.txt", "Local chat> ")
    put(local, "ui/rtbbs/en/notices/runtime-version.txt", "RT version ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/chat/wire-out.txt", "Sent to ${PEER_LOGIN}: ${TELEGRAM_TEXT}\n")
    put(local, "ui/rtbbs/en/chat/private-reception.txt", "Receive fixture ${TELEGRAM_TEXT}\n")
    put(local, "ui/rtbbs/en/chat/settings-end.txt", "Preferences end fixture\n")
    put(local, "ui/rtbbs/en/notices/chat-exit.txt", "Local chat exit\n")
    put(local, "ui/big-model/en/menus/telegram-destination.txt", "Task recipient> ")
    put(local, "ui/big-model/en/menus/telegram-text.txt", "Local telegram> ")
    put(local, "ui/big-model/en/notices/telegram-length.txt", "Telegram exceeds limit fixture\n")
    menus = "ui/rtbbs/en/menus"
    put(local, f"{menus}/private-talk-select.txt", "Local target> ")
    put(local, f"{menus}/private-talk-prompt.txt", "Local private #${TALK_TARGET}> ")
    put(local, "ui/rtbbs/en/notices/private-talk-open.txt", "Local conversation #${TALK_TARGET}\n")
    put(local, "ui/rtbbs/en/notices/private-talk-return.txt", "Local return\n")
    put(local, "ui/net-cock/en/menus/chat.txt", "Local NET-COCK chat\n")
    put(local, "ui/erika-k/en/menus/chat.txt", "Local chat room 0\n")
    put(local, "common/en/chat/speech.txt", "Spoke ${PEER_NAME}: ${TELEGRAM_TEXT}\n")
    put(local, "common/en/lists/online-row.txt", "Shared online ${PEER_LOGIN}\n")
    put(
        local,
        "ui/big-model/en/lists/peer-row.txt",
        "@IF PEER_ACCEPTS_TELEGRAM@Task ${PEER_NUMBER}@ELSE@Closed@ENDIF@ ${PEER_LOGIN}\n",
    )
    for profile in ("vs", "net-cock"):
        put(
            local,
            f"ui/{profile}/en/lists/peer-row.txt",
            "Station ${PEER_CONNECTION} ${PEER_LOGIN}@IF PEER_ACCEPTS_TELEGRAM@@ELSE@ refused@ENDIF@\n",
        )
    put(
        local,
        "ui/erika-k/en/lists/peer-row.txt",
        "Line ${PEER_CONNECTION} ${PEER_LOGIN} ${PEER_MEMO}\n",
    )
    put(local, "ui/erika-k/en/menus/telegram.txt", "Local telegram menu\n")
    put(local, "ui/erika-k/en/menus/chat-room.txt", "Local room picker\n")
    put(local, "ui/erika-k/en/menus/chat-room-prompt.txt", "Local room> ")
    put(local, "ui/ktbbs/en/menus/telegram-recipient.txt", "Local connection number> ")
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,ktbbs,big-model,vs,net-cock,erika-k",
    ]
    with ExitStack() as stack:
        server = stack.enter_context(
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=options,
                )
            )
        )
        peers = {}

        def peer(name):
            client = stack.enter_context(closing(Client(server.port)))
            hello = client.until()
            peers[name] = re.search(rb"RTBBS-PROBE (\d+)", hello)[1]
            client.cmd("RAW", b"RAW\r\n")
            client.cmd("LOGIN " + name, b"PASSWORD\r\n")
            client.cmd(password, f"LOGGED IN {name}\r\n".encode())
            return client

        refusing = peer("refusing")
        refusing.cmd("CHAT", b"CHAT OPEN\r\n")
        status = refusing.cmd("/TALK OFF", b"CHAT END\r\n")
        assert b"CHAT RECEIVE OFF" in status and b"Online roster finished" not in status, status
        refusing.cmd("//", b"CHAT CLOSED\r\n")
        ready = peer(receiver)
        memo = b"Memo @BOLD@ ${PEER_LOGIN}"
        ready.cmd(b"MEMO " + memo, b"MEMO SAVED\r\n")
        for name in extras:
            peer(name)
        viewer = stack.enter_context(closing(Client(server.port)))
        viewer.until()
        viewer.cmd("LOGIN viewer", b"> ")
        viewer.cmd(password)
        assert b"RT version Liner notes " in viewer.cmd("V")
        online = viewer.cmd("ONLINE")
        assert f"Online {receiver}: ".encode() + memo in online and b"\x1b" not in online, online
        assert (
            online.count(b"Online peer") == len(extras) and b"Online roster finished" in online
        ), online
        raw = ready.cmd("ONLINE", b"CHAT END\r\n")
        assert b"CHAT WHO " in raw and memo in raw and b"Online roster finished" not in raw, raw
        entry = viewer.cmd("CHAT", b"Local chat> ")
        assert b"Local chat entry" in entry, entry
        status = viewer.cmd("/TALK ON", b"Local chat> ")
        assert b"Receive fixture ON" in status and b"Preferences end fixture" in status, status
        assert b"Online roster finished" not in status, status
        left = viewer.cmd("//")
        assert b"Local chat exit" in left, left
        viewer.cmd("TALK", b"Local target> ")
        number = peers[receiver]
        prompt = b"Local private #" + number + b"> "
        talk = viewer.cmd(number, prompt)
        assert b"Local conversation #" + number in talk, talk
        private = b"private display @BOLD@ ${USER_NAME}"
        assert b"Sent to " + receiver.encode() + b": " + private in viewer.cmd(private, prompt)
        ready.until(b"CHAT PRIVATE FROM ")
        assert private in ready.until(b"\r\n")
        assert b"Local return" in viewer.cmd("//")

        def ui(profile, prompt):
            viewer.cmd("UI " + profile, b"UI preference saved.")
            viewer.until(prompt)

        ui("ktbbs", b"MAIN> ")
        viewer.cmd("T", b"Local connection number> ")
        viewer.cmd("0", b"MAIN> ")
        ui("mmm", b"MAIN>> ")
        assert b"Shared online " + receiver.encode() in viewer.cmd("LN ONLINE", b"MAIN>> ")
        for width in (80, 40):
            resize(viewer, width, 24)
            entry = viewer.cmd("chat", b"CHAT>> ")
            commands = entry.splitlines()
            paired = any(b"/who" in line and b"/wire ID TEXT" in line for line in commands)
            assert paired == (width == 80) and b"/wire ID TEXT" in entry, entry
            assert all(cell_count(line.decode("utf-8")) <= width for line in commands), entry
            if width == 80:
                time.sleep(0.55)  # TALK and room speech share the sender interval.
                payload = b"@BOLD@ ${PEER_NAME}"
                said = viewer.cmd(payload, b"CHAT>> ")
                assert b"Spoke viewer: " + payload in said, said
            viewer.cmd("/leave", b"MAIN>> ")
        resize(viewer, 80, 24)
        ui("big-model", b"BIG> ")
        choices = viewer.cmd("T", b"Task recipient> ")
        assert b"Closed refusing" in choices and b"Task 1 " + receiver.encode() in choices, choices
        assert choices.count(b"Task ") == len(extras) + 2, choices  # Eight rows and the prompt.
        viewer.cmd("1", b"Local telegram> ")
        assert b"Telegram exceeds limit fixture" in viewer.cmd("X" * 22, b"Local telegram> ")
        # The same connection keeps its chat send interval across UI switches.
        time.sleep(0.55)
        viewer.cmd("roster delivery", b"BIG> ")
        ready.until(b"CHAT PRIVATE FROM ")
        assert b"roster delivery" in ready.until(b"\r\n")

        ui("vs", b"VS> ")
        vs = viewer.cmd("/W", b"VS> ")
        assert re.search(rb"Station \d+ refusing refused\r\n", vs) and b"Station " in vs, vs
        assert b" viewer" not in vs, vs
        ui("net-cock", b"Menu> ")
        entry = viewer.cmd("CHAT", b"Chat> ")
        assert b"Local NET-COCK chat" in entry, entry
        net = viewer.cmd(".L", b"Chat> ")
        assert re.search(rb"Station \d+ refusing refused\r\n", net), net
        assert receiver.encode() in net and b" viewer" not in net, net
        viewer.cmd(".Q", b"Menu> ")
        ui("erika-k", b"MAIN> ")
        call = viewer.cmd("4", b"CALL> ")
        assert b"Local telegram menu" in call and memo in call, call
        assert re.search(rb"Line \d+ viewer ", call), call
        pick = viewer.cmd("X", b"Local room> ")
        assert b"Local room picker" in pick, pick
        entry = viewer.cmd("0", b"CHAT #0> ")
        assert b"Local chat room 0" in entry, entry
        roster = viewer.cmd("..", b"CALL> ")
        target = re.search(rb"Line (\d+) " + receiver.encode(), roster)
        assert target, roster
        viewer.cmd(target[1], b"Telegram> ")
        ready.close()
        stale = viewer.cmd("stale target", b"CALL> ")
        assert b"Telegram not delivered" in stale, stale


def check_auth_resources(runtime, root):
    board, members = root / "notes", root / "members"
    password = "render-auth-test-only-7218"
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as raw,
    ):
        auth(raw, "member", create=True, password=password)

    local = root / "local"
    put(
        local,
        "ui/rtbbs/en/prompts/rt-location.txt",
        "Local location ${PROMPT_AREA} [@IF HAS_PROMPT_USER@${PROMPT_USER}@ELSE@guest@ENDIF@] > ",
    )
    put(
        local,
        "ui/rtbbs/en/menus/password-prompt.txt",
        "@CLEAR@@BOLD@Local password ${USER_NAME}/${CONNECTION_NO}> @RESET@",
    )
    put(local, "ui/rtbbs/en/notices/password-enter.txt", "Local password instructions\n")
    put(local, "ui/rtbbs/en/notices/password-current.txt", "Local current-password instructions\n")
    put(local, "ui/rtbbs/en/notices/password-new.txt", "Local new-password instructions\n")
    put(local, "ui/rtbbs/en/notices/input-cancelled.txt", "Local cancellation notice\n")
    put(local, "ui/rtbbs/en/prompts/registration-field.txt", "Apply [${ITEM_TITLE}]> ")
    put(
        local,
        "ui/rtbbs/en/menus/settings-summary.txt",
        "Settings fixture ${LANGUAGE} ${TERM_COLUMNS}x${TERM_ROWS} / ${TRANSFER_PROTOCOL}\n",
    )
    put(local, "ui/mmm/en/menus/password-prompt.txt", "Local MMM password> ")
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "ALL",
        "--ui-allow",
        "rtbbs,mmm",
    ]
    prompt = b"Local password /0> "
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
        closing(Client(server.port)) as raw,
        closing(Client(server.port)) as mmm,
    ):
        assert b"Local location MAIN [guest] > " in client.until()
        entry = client.cmd("LOGIN member", prompt)
        assert b"Local password instructions" in entry and b"\x1b[" not in entry, entry
        signed_in = client.cmd(password)
        assert (
            b"Local location MAIN [member] > " in signed_in and password.encode() not in signed_in
        ), signed_in
        client.cmd("I")
        resize(client, 60, 24)
        assert b"Settings fixture en 60x24 / " in client.cmd("D")
        client.cmd("MENU")
        time.sleep(1.05)  # The existing credential throttle applies after login.
        current = client.cmd("PASSWD", prompt)
        assert b"Local current-password instructions" in current and b"member/0" not in current, (
            current
        )
        new = client.cmd(password, prompt)
        assert b"Local new-password instructions" in new and b"\x1b[" not in new, new
        assert b"Local cancellation notice" in client.cmd("/CANCEL")
        assert password.encode() not in client.wire

        raw.until()
        raw.cmd("RAW", b"RAW\r\n")
        entry = raw.cmd("LOGIN member", b"PASSWORD\r\n")
        assert b"Local password" not in entry, entry
        raw.cmd(password, b"LOGGED IN member\r\n")

        mmm.until()
        mmm.cmd("UI mmm", b"LOGIN>> ")
        mmm.cmd("login member", b"Local MMM password> ")
        assert password.encode() not in mmm.cmd(password, b"MAIN>> ")

    form = [
        *options,
        "--registration",
        "approval",
        "--id-mode",
        "auto",
        "--registration-form",
        "detailed",
    ]
    with (
        closing(
            Server(
                runtime, board, members=members, menu=True, telnet=True, language="en", options=form
            )
        ) as server,
        closing(Client(server.port)) as applicant,
    ):
        applicant.until()
        applicant.cmd("REGISTER", b"Apply [REALNAME]> ")
        applicant.cmd("", b"Apply [KANA]> ")
        assert b"Apply [" not in applicant.cmd("/CANCEL")


def check_menu_recovery(runtime, root):
    standard, local, old_menus = (root / name for name in ("standard", "local", "menus"))
    put(standard, "ui/rtbbs/en/menus/main.txt", "Verified standard menu\n")
    put(standard, "languages.txt", "de\n")
    put(standard, "ui/rtbbs/de/menus/main.txt", "Verified parent language menu\n")
    put(local, "ui/rtbbs/en/menus/main.txt", "Unverified local menu\n")
    put(local, "common/ja/banner.txt", "@UNKNOWN@\n")
    options = ["--display-dir", str(standard), "--display-local-dir", str(local), "--lang", "en"]
    assert validate(runtime, options).returncode == 2
    start = connect(runtime, [*options, "--menu", "--telnet"])
    assert b"Verified standard menu" in start and b"Unverified local menu" not in start, start
    parent = connect(runtime, [*options, "--lang", "de-AT", "--menu", "--telnet"])
    assert b"Verified parent language menu" in parent, parent

    put(old_menus, "en.txt", "Site main menu\n")
    put(old_menus, "ja.txt", "Site main menu\n")
    with (
        closing(
            Server(
                runtime, root / "notes", menu=True, telnet=True, language="en", menu_dir=old_menus
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        assert b"Site main menu" in client.until()
        assert b"INSTALL Settings" in client.cmd("I")

    work = root / "without-standard-menus"
    work.mkdir()
    previous = Path.cwd()
    try:
        os.chdir(work)
        with (
            closing(
                Server(
                    runtime,
                    root / "notes",
                    menu=True,
                    telnet=True,
                    language="en",
                    menu_dir=old_menus,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            assert b"Site main menu" in client.until()
            settings = client.cmd("I")
            assert b"Language, paging and preferences" in settings, settings
    finally:
        os.chdir(previous)


def check_charset_resources(runtime, root):
    local = root / "local"
    put(local, "common/en/menus/charset-help.txt", "Active codec: ${CHARSET_NAME}\n")
    put(local, "common/en/menus/charset-list.txt", "Codecs: ${CHARSET_LIST}\n")
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_CHARSET_INVALID=Codec rejected\nGUIDE_CHARSET_LOGIN=Sign in to save\n"
        "GUIDE_CHARSET_SELECTED=Using ${CHARSET_NAME}\nGUIDE_CHARSET_SAVED=Codec saved\n"
        "GUIDE_CHARSET_RESET=Codec preference cleared\n",
    )
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        assert b"Active codec: UTF-8" in client.cmd("CHARSET")
        assert b"Codecs: UTF-8" in client.cmd("CHARSET LIST")
        assert b"Codec rejected" in client.cmd("CHARSET UTF-16")
        # A rejected selection keeps the active codec. Only the command word
        # is folded and spaces before the value are skipped.
        assert b"Active codec: UTF-8" in client.cmd("charset")
        assert b"Using UTF-8" in client.cmd("cHaRsEt   utf-8")
        assert b"Codecs: UTF-8" in client.cmd("charset    list")
        assert b"Codecs:" not in client.cmd("CHARSETS LIST")
        assert b"Sign in to save" in client.cmd("CHARSET SAVE")
        client.cmd("REGISTER reader", b"> ")
        client.cmd("charset-test-only-8721")
        assert b"Using UTF-8" in client.cmd("CHARSET UTF-8")
        assert b"Codec saved" in client.cmd("CHARSET SAVE")
        assert b"Codec preference cleared" in client.cmd("CHARSET RESET")


def check_rtbbs_reply_resources(runtime, root):
    for lang in ("ja", "en"):
        site, board, members = (root / lang / name for name in ("site", "board", "members"))
        prefix = f"ui/rtbbs/{lang}"
        put(site, prefix + "/errors.txt", f"GUIDE_RT_ERR_WAIT=Wait range {lang}\n")
        put(
            site,
            prefix + "/messages.txt",
            f"ERROR_ADMIN=Operator required {lang}\n"
            f"GUIDE_RT_RESULT_PAGER_SIZE=Resized {lang}\n"
            f"GUIDE_RT_RESULT_AUTHOR_CHANGED=New owner ${{ROW_PARENT_ID}} / article ${{ITEM_ID}} {lang}\n",
        )
        with closing(Server(runtime, board, members=members)) as seed:
            for name in ("operator", "reader"):
                with closing(Raw(seed.port)) as raw:
                    auth(raw, name, create=True)
                    if name == "operator":
                        article = post(raw, "Authorship", "Original text.")
        put(root / lang, "admins", "1\n")
        options = ["--display-local-dir", str(site)]
        with closing(
            Server(
                runtime,
                board,
                members=members,
                admins=root / lang / "admins",
                language=lang,
                menu=True,
                telnet=True,
                options=options,
            )
        ) as server:
            for name in ("operator", "reader"):
                with closing(Client(server.port)) as client:
                    client.until()
                    assert f"Wait range {lang}".encode() in client.cmd("WAIT 0")
                    assert f"Resized {lang}".encode() in client.cmd("PAGER SIZE 80 24")
                    client.cmd("LOGIN " + name, b"> ")
                    client.cmd(PASSWORD)
                    result = client.cmd(f"AUTHOR {article} 2 CONFIRM")
                    marker = f"New owner 2 / article {article} {lang}".encode()
                    if name == "operator":
                        assert marker in result, result
                    else:
                        assert (
                            f"Operator required {lang}".encode() in result and marker not in result
                        ), result
            with closing(Client(server.port)) as raw:
                raw.until()
                raw.cmd("RAW", b"RAW\r\n")
                assert b"ERR WAIT 1..5000" in raw.cmd("WAIT 0", b"ERR WAIT 1..5000\r\n")
                assert b"PAGER SIZE SET" in raw.cmd("PAGER SIZE 80 24", b"PAGER SIZE SET\r\n")
        put(site, prefix + "/errors.txt", "UNKNOWN_REPLY=bad\n")
        rejected = validate(runtime, ["--display-dir", str(defaults), *options])
        assert rejected.returncode == 2 and b"errors.txt:1:" in rejected.stderr, rejected


def check_rtbbs_three_notices(runtime, root):
    local, admins = root / "local", root / "admins"
    put(root, "admins", "1\n")
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    for lang in ("ja", "en"):
        # Saved member preferences take precedence over the station default.
        board, members = root / ("board-" + lang), root / ("members-" + lang)
        with closing(Server(runtime, board, members=members, language=lang)) as server:
            for name in ("operator", "reader", "delegate"):
                with closing(Raw(server.port)) as member:
                    auth(member, name, create=True)
        with (
            closing(Server(runtime, board, members=members, admins=admins)) as seed,
            closing(Raw(seed.port)) as admin,
        ):
            auth(admin, "operator")
            admin.send(b"SIGOP 1 3\n")
            admin.expect(b"SIGOP SET 1 3")
        directory = f"ui/rtbbs/{lang}"
        put(local, directory + "/menus/login-admin.txt", f"Operator commands {lang}\n")
        put(
            local,
            directory + "/messages.txt",
            f"GUIDE_RT_HELP_CLOSED=Closed {lang}\n"
            f"GUIDE_RT_SIGOP_HELP_LINK=Delegated help {lang}\n"
            f"GUIDE_RT_SYSOP_MAIL_NO_DRAFT=Cannot save {lang}\n"
            f"GUIDE_RT_LOGIN_UNREAD=Boards ${{UNREAD_BOARDS}} articles ${{NOTICE_COUNT}} {lang}\n"
            f"GUIDE_RT_MAIL_NOTICE=Mailbox ${{NOTICE_COUNT}} {lang}\n"
            f"GUIDE_RT_SYSOP_MAIL_EDIT=Writing {lang}\n"
            f"GUIDE_RT_SYSOP_MAIL_SENT=Sent {lang}\n"
            f"GUIDE_RT_SYSOP_MAIL_RATE=Please wait {lang}\n",
        )
        put(local, directory + "/menus/editor-body-prompt.txt", "Body fixture> ")
        put(local, directory + "/menus/article-more.txt", "Continue fixture> ")
        put(local, directory + "/help/read.txt", "Read fixture\n" * 24)
        with closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language=lang,
                options=options,
            )
        ) as server:
            for name in ("operator", "reader", "delegate"):
                with closing(Client(server.port)) as client:
                    marker = f"Operator commands {lang}".encode()
                    assert marker not in client.until()
                    client.cmd("LOGIN " + name, b"> ")
                    login = client.cmd(PASSWORD)
                    assert name.encode() in login and ((marker in login) == (name == "operator")), (
                        login
                    )
                    assert f"Boards 0 articles 0 {lang}".encode() in login, login
                    assert f"Mailbox 0 {lang}".encode() in login, login
                    client.cmd("PAGER OFF")
                    help_index = client.cmd("HELP")
                    assert (f"Delegated help {lang}".encode() in help_index) == (
                        name in ("operator", "delegate")
                    ), help_index
                    if name != "reader":
                        continue
                    client.cmd("PAGER SIZE 80 7")
                    client.cmd("PAGER ON")
                    for cancel in ("Q", "/CANCEL"):
                        client.cmd("HELP READ", b"Continue fixture> ")
                        reply = client.cmd(cancel)
                        assert f"Closed {lang}".encode() in reply, (lang, cancel, reply)
                    reply = client.cmd("SYSOPMAIL notice", b"Body fixture> ")
                    assert f"Writing {lang}".encode() in reply, reply
                    reply = client.cmd("/SAVE", b"Body fixture> ")
                    assert f"Cannot save {lang}".encode() in reply
                    client.cmd("test body", b"Body fixture> ")
                    client.cmd(".", f"Sent {lang}".encode())
                    client.until()
                    reply = client.cmd("SYSOPMAIL second")
                    assert f"Please wait {lang}".encode() in reply, reply
    print(
        "PASS: RTBBS administrator login, HELP dismissal and SYSOPMAIL draft refusal in both languages"
    )


def check_call_and_vault_notices(runtime, root):
    board, members, local, vault = (root / key for key in ("board", "members", "local", "vault"))
    put(root, "admins", "1\n")
    put(root, "payload", "Test payload\n")
    put(local, "ui/mash/en/messages.txt", "GUIDE_SYSOP_CALL_DEFAULT=Help at the desk\n")
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_FILE_REMOVED=Removed file #${ITEM_ID}\n"
        "GUIDE_FILE_BOARD_SETTINGS=Library ${VAULT_BOARD_PATH} [${VAULT_BOARD_READ}]\n"
        "GUIDE_FILE_BOARD_OPTIONS=Order ${VAULT_BOARD_ORDER}, keep ${VAULT_BOARD_KEEP}\n",
    )
    vaultctl = Path(runtime).with_name("vaultctl")
    for args in (
        ("init", vault),
        ("board-set", vault, "-", "all", "member"),
        ("import", vault, root / "payload", "sample.txt", "fixture"),
    ):
        subprocess.run([vaultctl, *args], check=True, capture_output=True)
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "caller"):
            with closing(Raw(server.port)) as member:
                auth(member, name, create=True)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mash,ktbbs,erika-k",
    ]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=root / "admins",
                vault=vault,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as operator,
        closing(Client(server.port)) as caller,
    ):
        for client, name in ((operator, "operator"), (caller, "caller")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
        operator.cmd("FILEBOARDOPTIONS -|BOARD 7 13")
        caller.cmd("UI mash", b"UI preference saved.")
        caller.until(b"MAIN>> ")
        assert b"SYSOP notified" in caller.cmd("$", b"MAIN>> ")
        operator.until(b"Help at the desk")
        operator.cmd("UI ktbbs", b"UI preference saved.")
        operator.until(b"MAIN> ")
        operator.cmd("F", b"File board (? list / 0 back) > ")
        operator.cmd("", b"FILE> ")
        report = operator.cmd("H", b"FILE> ")
        assert b"Library - [all]" in report and b"Order 7, keep 13" in report, report
        caller.cmd("UI erika-k", b"UI preference saved.")
        caller.until(b"MAIN> ")
        caller.cmd("FKILL 1", b"[Y/N]> ")
        refused = caller.cmd("Y", b"FILE> ")
        assert b"Removed file" not in refused, refused
        assert b"sample.txt" in operator.cmd("L", b"FILE> ")
        operator.cmd("0", b"MAIN> ")
        operator.cmd("UI erika-k", b"UI preference saved.")
        operator.until(b"MAIN> ")
        operator.cmd("FKILL 1", b"[Y/N]> ")
        receipt = operator.cmd("Y", b"FILE> ")
        assert b"Removed file #1" in receipt, receipt
        assert b"sample.txt" not in operator.cmd("FX", b"FILE> ")
    print("PASS: customized SYSOP call, vault settings and authorized delete receipt")


def check_admin_broadcasts(runtime, root):
    local, board, members, admins = (
        root / name for name in ("local", "board", "members", "admins")
    )
    put(root, "admins", "1\n")
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_ADMIN_NOTICE=Bulletin ${UI_NAME}: ${NOTICE_TEXT}\n"
        "GUIDE_SHUTDOWN_NOTICE=${NOTICE_TEXT} in ${NOTICE_SECONDS} seconds\n"
        "GUIDE_SHUTDOWN_CANCELLED=Schedule cleared ${UI_NAME}\n",
    )
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        ",".join(PROFILES),
    ]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as operator,
        closing(Client(server.port)) as reader,
    ):
        for client, name in ((operator, "operator"), (reader, "reader")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
        for name, prompt in zip(PROFILES, PROMPTS):
            if name != "rtbbs":
                reader.cmd("UI " + name, b"UI preference saved.")
                reader.until(prompt)
            operator.cmd("ANNOUNCE literal-${NOTICE_SECONDS}")
            reader.until(f"Bulletin {name}: literal-${{NOTICE_SECONDS}}\r\n".encode())
            operator.cmd("SHUTDOWN 90 maintenance")
            reader.until(b"maintenance in 90 seconds\r\n")
            operator.cmd("SHUTDOWN CANCEL")
            reader.until(f"Schedule cleared {name}\r\n".encode())
    print(
        "PASS: authorized broadcasts, scheduled shutdown and cancellation across ten terminal UIs"
    )


def check_charset_transport_notices(runtime, root):
    local = root / "local"
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_CHARSET_RESTORED=@BOLD@復元 ${CHARSET_NAME}@RESET@|${USER_NAME}|\n"
        "GUIDE_CHARSET_RESTORE_FAILED=復元失敗 ${CHARSET_NAME}\n"
        "GUIDE_CHARSET_RETRY=再入力 ${CHARSET_NAME}|${USER_NAME}|\n",
    )

    def start():
        return Server(
            runtime,
            root / "board",
            members=root / "members",
            menu=True,
            telnet=True,
            language="en",
            options=[
                "--display-dir",
                str(defaults),
                "--display-local-dir",
                str(local),
                "--display-ansi",
            ],
        )

    password = "codec-restore-test-8721"
    encodings = ("CP932", "Shift_JIS", "EUC-JP")
    with closing(start()) as server, closing(Client(server.port)) as first:
        first.until()
        choices = first.cmd("CHARSET LIST")
        codec = next((name for name in encodings if name.encode() in choices), None)
        if not codec:
            assert not os.environ.get("LINER_NOTES_REQUIRE_CHARSETS")
            print("SKIP custom charset notices: no legacy codec available")
            return
        first.cmd("CHARSET " + codec)
        first.cmd("REGISTER reader", b"> ")
        first.cmd(password)
        assert b"CHARSET SAVED" in first.cmd("CHARSET SAVE")

    with closing(start()) as server, closing(Client(server.port)) as restored:
        restored.until()
        restored.cmd("LOGIN reader", b"> ")
        login = restored.cmd(password)
        marker = f"復元 {codec}||\r\n".encode(codec)
        assert login.index(marker) < login.index(b"Logged in as reader"), login
        assert b"\x1b[1m" not in login.split(marker)[0][-4:]
        bad_lead = b"\xa4" if codec == "EUC-JP" else b"\x82"
        retry = f"再入力 {codec}||\r\n".encode(codec)
        invalid = restored.cmd(b"PING" + bad_lead)
        assert retry in invalid and b"PONG" not in invalid, invalid
        assert b"PONG" in restored.cmd("PING")
        assert "復元 UTF-8||\r\n".encode() in restored.cmd("LOGOUT")
        # Start a separate login attempt on a fresh connection so the earlier
        # session's authentication throttle cannot stand in for a password prompt.
        with closing(Client(server.port)) as guest:
            guest.until()
            guest.cmd("CHARSET " + codec)
            password_prompt = b"Password (8-128 bytes)> "
            guest.cmd("LOGIN reader", password_prompt)
            secret = guest.cmd(b"discarded-secret" + bad_lead, password_prompt)
            assert retry in secret and b"discarded-secret" not in guest.wire, secret
            assert b"Logged in as reader" in guest.cmd(password)

    unavailable = next((name for name in encodings if name.encode() not in choices), None)
    if unavailable:
        # Model a saved preference imported from a station with a different iconv.
        with closing(sqlite3.connect(root / "board.features.sqlite")) as db, db:
            assert (
                db.execute(
                    "UPDATE terminal_charsets SET encoding=? WHERE user=1",
                    (encodings.index(unavailable) + 1,),
                ).rowcount
                == 1
            )
        with closing(start()) as server, closing(Client(server.port)) as client:
            client.until()
            client.cmd("LOGIN reader", b"> ")
            login = client.cmd(password)
            assert f"復元失敗 {unavailable}\r\n".encode() in login, login
            assert b"CHARSET UTF-8" in client.cmd("CHARSET")
        print("PASS unavailable saved codec:", unavailable)


def check_stock_settings_and_role_guides(runtime, root):
    # Relocate the executable beside an installed stock tree. Exercise the path
    # without --display-dir, which previously ignored the settings catalog.
    installed = root / "bin" / Path(runtime).name
    installed.parent.mkdir()
    shutil.copy2(runtime, installed)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    for lang in ("ja", "en"):
        catalog = stock / f"common/{lang}/messages.txt"
        text = catalog.read_text(encoding="utf-8")
        for key, value in (
            ("THEME_LIST", "Color choices"),
            ("THEME_ERROR", "Unknown color"),
            ("LANGUAGE_LIST", "Locales ${LANGUAGE_LIST}"),
        ):
            text, changes = re.subn(rf"^{key}=.*$", f"{key}={value} {lang}", text, flags=re.M)
            assert changes == 1, (key, lang)
        catalog.write_text(text, encoding="utf-8")
        board, members = root / ("board-" + lang), root / ("members-" + lang)
        options = ["--ui-policy", "ALL", "--ui-allow", ",".join(PROFILES)]
        with (
            closing(
                Server(
                    str(installed),
                    board,
                    members=members,
                    telnet=True,
                    menu=True,
                    language=lang,
                    options=options,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until()
            client.send(f"REGISTER visitor\r\n{PASSWORD}\r\n".encode())
            client.until()
            assert f"Locales ja en {lang}".encode() in client.cmd("LANG LIST")
            for name, prompt in zip(PROFILES, PROMPTS):
                if name != "rtbbs":
                    client.cmd(
                        f"UI {name}",
                        (
                            "UIの希望設定を保存しました。"
                            if lang == "ja"
                            else "UI preference saved."
                        ).encode(),
                    )
                    client.until(prompt)
                assert f"Color choices {lang}".encode() in client.cmd("THEME LIST", prompt), name
                assert f"Unknown color {lang}".encode() in client.cmd("THEME unknown", prompt), name
                if name == "mmm":
                    client.cmd("term", b"TERM>> ")
                    assert f"Locales ja en {lang}".encode() in client.cmd("lang list", b"TERM>> ")
                    client.cmd(".", prompt)

    board, members, admins = root / "roles", root / "accounts", root / "admins"
    put(root, "admins", "1\n")
    with closing(Server(runtime, board, members=members, language="en")) as seed:
        for name in ("operator", "delegate", "reader"):
            with closing(Raw(seed.port)) as client:
                auth(client, name, create=True)
    with closing(Server(runtime, board, members=members, admins=admins, language="en")) as seed:
        with closing(Raw(seed.port)) as client:
            auth(client, "operator")
            client.send(b"SIGOP 1 2\n")
            client.expect(b"SIGOP SET 1 2")
    legacy = root / "legacy"
    for lang in ("en", "ja"):
        put(legacy, lang + ".txt", "Start ${USER_NAME}\n[ADMIN_MENU]\nFinish\n[ADMIN_MENU]\n")
    put(stock, "ui/rtbbs/en/menus/login-admin.txt", "Operator guide\n")
    put(stock, "ui/rtbbs/en/menus/sigop-hint.txt", "Moderator guide\n")
    with closing(
        Server(
            str(installed),
            board,
            members=members,
            admins=admins,
            menu_dir=legacy,
            telnet=True,
            menu=True,
            language="en",
        )
    ) as server:
        for name in ("operator", "delegate", "reader"):
            with closing(Client(server.port)) as client:
                guest = client.until()
                assert b"Operator guide" not in guest and b"Moderator guide" not in guest
                client.cmd("LOGIN " + name, b"> ")
                client.cmd(PASSWORD)
                menu = client.cmd("?")
                start = menu.index(b"Start ${USER_NAME}")
                end = menu.index(b"Finish", start)
                assert menu.count(b"Operator guide") == (name == "operator"), (name, menu)
                assert menu.count(b"Moderator guide") == (name == "delegate"), (name, menu)
                if name != "reader":
                    assert b"guide" in menu[start:end], menu


def check_installed_help_and_selector(runtime, root):
    exe = root / "bin" / Path(runtime).name
    exe.parent.mkdir()
    shutil.copy2(runtime, exe)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    board, members = root / "board", root / "members"
    with closing(Server(runtime, board, members=members)) as seed:
        for lang in ("ja", "en"):
            with closing(Raw(seed.port)) as raw:
                auth(raw, "reader" + lang, create=True)
    options = ["--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mmm"]
    # Exercise a stock installation without the optional legacy help directory.
    previous = Path.cwd()
    try:
        os.chdir(root)
        for lang in ("ja", "en"):
            rt = f"ui/rtbbs/{lang}/"
            put(stock, rt + "help/read.txt", f"Installed {lang} reading guide\n")
            put(stock, rt + "help/unknown.txt", f"Installed {lang} topic index hint\n")
            put(stock, rt + "prompts/editor-next-line.txt", "Line ${ROW_NUMBER}: ")
            put(stock, rt + "menus/editor-body-prompt.txt", "Text> ")
            put(stock, f"ui/mmm/{lang}/panels/selector-key.txt", "(${ROW_NUMBER})")
            with (
                closing(
                    Server(
                        str(exe),
                        board,
                        members=members,
                        menu=True,
                        telnet=True,
                        language=lang,
                        options=options,
                    )
                ) as server,
                closing(Client(server.port)) as client,
            ):
                client.until()
                assert f"Installed {lang} reading guide".encode() in client.cmd("HELP READ")
                assert f"Installed {lang} topic index hint".encode() in client.cmd("HELP invalid")
                client.cmd("LOGIN reader" + lang, b"> ")
                client.cmd(PASSWORD)
                client.cmd("POST sample", b"Text> ")
                result = client.cmd("/M", b"Text> ")
                if b"Line 1: " not in result:
                    result = client.cmd("/M", b"Text> ")
                assert b"Line 1: Text> " in result, result
                assert b"Line 2: Text> " in client.cmd("first line", b"Text> ")
                client.cmd("/CANCEL")
                client.cmd("0")  # Return from the board to the RTBBS main menu.
                saved = "UIの希望設定を保存しました。" if lang == "ja" else "UI preference saved."
                client.cmd("UI mmm", saved.encode())
                client.until(b"MAIN>> ")
                choices = client.cmd("UI", b"MAIN>> ")
                assert re.search(rb"\| +\(1\) +rtbbs +\|", choices), choices
                assert re.search(rb"\| +\(2\) +mmm +\|", choices), choices
                client.cmd("UI 1", b"] > ")
        (stock / "ui/rtbbs/en/help/read.txt").unlink()
        with (
            closing(
                Server(str(exe), board, members=members, menu=True, language="en", telnet=True)
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until()
            reply = client.cmd("HELP READ")
            assert (
                b"menu file unavailable" in reply and b"RTBBS-style boards and reading" not in reply
            ), reply
    finally:
        os.chdir(previous)


def check_legacy_admin_reports(runtime, root):
    exe = root / "bin" / Path(runtime).name
    exe.parent.mkdir()
    shutil.copy2(runtime, exe)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    board, members, admins = root / "board", root / "members", root / "admins"
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    put(root, "admins", "1\n")
    notice = b"Liner notes BBS: menu file unavailable"
    directory = "ui/rtbbs/en"
    for missing in (False, True):
        if missing:
            # Remove every fallback for the row, leaving a valid heading/footer.
            for row in stock.glob("**/lists/admin-connection-row.txt"):
                row.unlink()
            for file in (
                "reader/board-options.txt",
                "reader/board-settings.txt",
                "notices/member-rights.txt",
            ):
                (stock / directory / file).unlink()
        else:
            put(
                stock,
                "common/en/lists/admin-connection-row.txt",
                "Circuit ${ADMIN_CONNECTION_ID} ${ADMIN_CONNECTION_LOGIN}\n",
            )
            put(
                stock,
                directory + "/reader/board-options.txt",
                "Policy ${ITEM_ID}: ${BOARD_ORDER} ${BOARD_MAX_ARTICLES} ${BOARD_MAX_BYTES} ${BOARD_LOG_KEEP} "
                "@IF BOARD_MENU@menu@ELSE@board@ENDIF@ @IF BOARD_PASSWORD_SET@locked@ELSE@open@ENDIF@\n",
            )
        with (
            closing(
                Server(
                    str(exe),
                    board,
                    members=members,
                    admins=admins,
                    menu=True,
                    telnet=True,
                    language="en",
                )
            ) as server,
            closing(Client(server.port)) as admin,
            closing(Client(server.port)) as reader,
        ):
            for client, name in ((admin, "operator"), (reader, "reader")):
                client.until()
                client.cmd("LOGIN " + name, b"> ")
                client.cmd(PASSWORD)
            report = admin.cmd("CONNECTIONS")
            policy = admin.cmd("BOARDOPTIONS 1")
            info = admin.cmd("BOARDINFO 1")
            rights = admin.cmd("RIGHTS 2")
            if missing:
                assert all(notice in page for page in (report, policy, info, rights)), (
                    report,
                    policy,
                    info,
                    rights,
                )
                assert b"All connections" not in report and b"CONNECTION " not in report, report
                assert b"Board options:" not in policy and b"Member 2: level" not in rights
            else:
                assert (
                    b"All connections" in report and b"Circuit " in report and b" reader" in report
                ), report
                assert re.search(rb"Policy 1: [0-9]+ [0-9]+ [0-9]+ [0-9]+ board open", policy), (
                    policy
                )
                assert (
                    b"ID|parent|read|write|title|description" in info
                    and b"1|0|" in info
                    and b"Member 2:" in rights
                ), (info, rights)
            assert b"Circuit " not in reader.cmd("CONNECTIONS")
            assert b"Policy 1:" not in reader.cmd("BOARDOPTIONS 1")
        with (
            closing(Server(str(exe), board, members=members, admins=admins)) as server,
            closing(Raw(server.port)) as raw,
        ):
            auth(raw, "operator")
            raw.send(b"BOARDOPTIONS 1\n")
            assert raw.line().startswith(b"BOARDOPTIONS 1 BOARD ORDER ")


def check_runtime_guides(runtime, root):
    local = root / "local"
    put(local, "common/en/notices/idle-closed.txt", "Local idle limit reached.\n")
    put(local, "common/en/messages.txt", "GUIDE_UI_DENIED=Local UI restriction.\n")
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
        "--ui-default",
        "rtbbs",
        "--ui-allow",
        "rtbbs",
        "--idle-seconds",
        "4",
    ]
    with (
        closing(
            Server(runtime, root / "board", menu=True, telnet=True, language="en", options=options)
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        assert b"Local UI restriction." in client.cmd("UI mmm")
        client.until(b"Local idle limit reached.\r\n")


def check_door_menus(runtime, root):
    game = root / "game"
    put(root, "game", "#!/bin/sh\nexit 0\n")
    game.chmod(0o700)
    title = "Sample @BOLD@ ${DOOR_ID}"
    put(root, "doors.conf", f"7|0|60|{game}|{root}|{title}\n8|5|60|{game}|{root}|Private Door\n")
    doors = ["--doors", str(root / "doors.conf")]
    password = "door-list-test-8721"
    with (
        closing(Server(runtime, root / "board", members=root / "members", options=doors)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "doorreader", create=True, password=password)
        client.send(b"GAMES\n")
        assert [client.line(), client.line(), client.line()] == [
            b"GAMES",
            f"GAME 7 60 {title}".encode(),
            b"END GAMES",
        ]

    local = root / "local"
    put(local, "ui/rtbbs/en/menus/game-row.txt", "Door ${DOOR_ID:02}  ${DOOR_TITLE}\n")
    put(local, "common/en/menus/game-row.txt", "Application ${DOOR_ID:02}  ${DOOR_TITLE}\n")
    options = [
        *doors,
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm",
    ]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN doorreader", b"> ")
        client.cmd(password)
        listing = client.cmd("GAMES", b"Games [number:play Enter/L:list 0:main] > ")
        assert f"Door 07  {title}\r\n".encode() in listing, listing
        assert b"Private Door" not in listing and b"\x1b" not in listing, listing
        client.cmd("0")
        client.cmd("UI mmm", b"UI preference saved.")
        client.until(b"MAIN>> ")
        listing = client.cmd("games", b"GAMES>> ")
        assert f"Application 07  {title}\r\n".encode() in listing, listing
        assert b"Private Door" not in listing and b"\x1b" not in listing, listing


def check_standard_menus(
    runtime, root, language, width, admin=False, disabled=False, submenus=False
):
    root.mkdir()
    admins = root / "admins" if admin else None
    password = "menu-test-only-8721"
    mail_id, vault, zhelper = None, None, None
    if admin or submenus:
        with closing(Server(runtime, root / "board", members=root / "members")) as server:
            with closing(Raw(server.port)) as client:
                auth(client, "menuuser", create=True, password=password)
            if submenus:
                with closing(Raw(server.port)) as client:
                    auth(client, "fixture", create=True)
                    mail_id = send_mail(
                        client, "menuuser", "Submenu acceptance", "Body from fixture"
                    )
    if admins:
        put(root, "admins", "1\n")
    if submenus:
        vault = root / "vault"
        vaultctl = Path(runtime).with_name("vaultctl")
        subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
        for path in ("-", "UTILITY"):
            subprocess.run(
                [vaultctl, "board-set", vault, path, "all", "member"],
                check=True,
                capture_output=True,
            )
        if admin:
            # Offer transfer commands without starting the helper or a transfer.
            zhelper = root / "zhelper"
            put(root, "zhelper", "#!/bin/sh\nexit 1\n")
            zhelper.chmod(0o700)
    flags = ["--disable", "mail", "--disable", "chat", "--disable", "vault"] if disabled else []
    options = [
        "--display-dir",
        str(defaults),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        ",".join(PROFILES),
        *flags,
    ]
    for level in range(6):
        options.extend(("--level-seconds", f"{level}:1200"))
    titles = (
        ("Liner Notes / MMM", "Liner Notes / MMM"),
        ("MASH | Main", "MASH | 主メニュー"),
        ("KTBBS | Main", "KTBBS | 主メニュー"),
        ("BIG-Model | Main", "BIG-Model | 主メニュー"),
        ("WANI-BBS | /", "WANI-BBS | /"),
        ("NET-COCK | Menu mode", "NET-COCK | メニュー方式"),
        ("VS | Main", "VS | 主メニュー"),
        ("WWIV / Liner Notes  [BBS]", "WWIV / Liner Notes  [BBS]"),
        ("Liner Notes | ERIKA-K style", "Liner Notes | 絵理香K版風"),
    )
    index = int(language == "ja")
    saved = ("UI preference saved.", "UIの希望設定を保存しました。")[index].encode()
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                admins=admins,
                vault=vault,
                zhelper=zhelper,
                telnet=True,
                menu=True,
                language=language,
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        resize(client, width, 24)
        action = "LOGIN" if (admin or submenus) else "REGISTER"
        client.send(f"{action} menuuser\r\n{password}\r\n".encode())
        client.until()
        for name, prompt, heading in zip(PROFILES[1:], PROMPTS[1:], titles):
            response = client.cmd(f"UI {name}", saved) + client.until(prompt)
            screen = response.decode("utf-8")
            title = heading[index]
            assert title in screen, (name, screen)
            body = screen[screen.index(title) :]
            lines = body.splitlines()
            assert all(cell_count(line) <= width for line in lines), (name, width, body)
            if width >= 80:
                assert len(lines) <= 24, (name, width, body)
            assert "@COL" not in body and "@IF" not in body and "\x1b" not in body, body
            if name == "ktbbs" and not disabled:
                item = ("N  News", "N  新着")[index]
                row = next(line for line in lines if item in line)
                mail = ("M  Mail", "M  メール")[index]
                if width >= 80:
                    assert cell_count(row[: row.index(mail)]) == 54, body
                else:
                    assert mail not in row and any(mail in line for line in lines), body
            if name == "net-cock":
                admin_row = ("5.  Board management", "5.  ボード管理")[index]
                exit_row = ("Disconnect", "切断")[index]
                assert (admin_row in body) == admin, body
                assert f"{9 if admin else 6}.  {exit_row}" in lines, body
                assert (("3.  Mail", "3.  メール")[index] in lines) != disabled, body
            if name == "vs":
                assert ("[News: number order]", "[ニュース：番号連続]")[index] in body, body
            if name == "wwiv":
                time_label = ("Time Left", "残り時間")[index]
                assert bool(re.search(rf"{time_label}  \d\d:\d\d:\d\d", body)) != admin, body
                for item in (
                    ("Enter PDS", "PDSシステムへ移動"),
                    ("Incoming mail", "着信メール"),
                    ("Call SYSOP", "SYSOP呼び出し"),
                ):
                    assert (item[index] in body) != disabled, body
            if name == "erika-k":
                for code in ("2  FM", "3  MAIL", "4  C"):
                    assert (code in body) != disabled, body
            if submenus:
                check_submenus(client, name, prompt, language, width, admin, bool(zhelper), mail_id)
        assert password.encode() not in client.wire


def check_help_and_conference(runtime, root):
    standard, local, legacy = (root / name for name in ("standard", "local", "help"))
    shutil.copytree(defaults, standard)
    shutil.copytree(defaults.parents[1] / "help", legacy)
    put(standard, "ui/rtbbs/en/help/read.txt", "Standard read reference\n")
    put(standard, "ui/rtbbs/en/help/unread.txt", "Standard unread reference\n")
    put(legacy, "en/read.txt", "Legacy read @UNKNOWN@ ${USER_NAME}\n")
    put(legacy, "en/unread.txt", "Legacy unread @UNKNOWN@ ${USER_NAME}\n")
    put(local, "ui/rtbbs/en/help/read.txt", "Local read for ${USER_NAME}\n")
    put(local, "ui/rtbbs/en/help/chat.txt", "Local chat reference\n")
    put(local, "ui/rtbbs/en/help/editor.txt", "Local editor reference\n")
    put(local, "ui/rtbbs/en/help/admin.txt", "Staff help fixture\n")
    put(local, "common/en/messages.txt", "GUIDE_TOPIC_MISSING=No such visible topic.\n")
    put(
        local,
        "ui/mmm/en/menus/talk.txt",
        "@IF IN_CONFERENCE_ROOM@Inside conference ${CONFERENCE_ROOM}"
        "@ELSE@Choose conference@ENDIF@\n",
    )
    put(local, "common/en/lists/conference-room-row.txt", "Room ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(
        local,
        "common/en/lists/conference-line-row.txt",
        "Room ${CONFERENCE_ROOM} #${ITEM_ID}: ${ITEM_TITLE}\n",
    )
    put(local, "ui/vs/en/menus/direct-write.txt", "Local direct writing\n")
    put(local, "ui/vs/en/help/direct-write.txt", "Local direct writing syntax\n")
    put(local, "ui/net-cock/en/help/command-mode.txt", "Local command reference\n")
    editor_views = {
        "notices/editor-mode-line.txt": "Fixture line editor\n",
        "notices/editor-mode-beta.txt": "Fixture beta editor\n",
        "notices/editor-numbering.txt": "Fixture numbers @IF EDITOR_NUMBERS@on@ELSE@off@ENDIF@\n",
        "menus/editor-memo-prompt.txt": "Fixture memo> ",
        "menus/editor-retry-confirm.txt": "Fixture retry> ",
        "menus/editor-prompt.txt": "Local lines> ",
        "menus/editor-clear-buffer.txt": "Keep or replace> ",
        "menus/editor-clear-choice.txt": "Choose Y or N> ",
        "notices/editor-receive-idle.txt": "Receiving fixture lines\n",
        "notices/editor-receive-complete.txt": "Fixture lines received\n",
        "editor/existing-line.txt": "Original ${ROW_NUMBER} | ${ROW_DESCRIPTION}\n",
        "menus/editor-search-prompt.txt": "Find test text> ",
        "notices/editor-search-matches.txt": "Fixture matches ${LIST_ROW_COUNT}\n",
    }
    for path, data in editor_views.items():
        put(local, "ui/rtbbs/en/" + path, data)
    put(
        local,
        "common/en/menus/talk-prompt.txt",
        "@IF IN_CONFERENCE_ROOM@Discussion ${CONFERENCE_ROOM}> @ELSE@Rooms> @ENDIF@",
    )
    put(local, "common/en/notices/conference-not-found.txt", "Unknown room fixture\n")
    put(local, "common/en/notices/conference-input-limit.txt", "Line too long fixture\n")
    put(local, "ui/vs/en/menus/direct-board-prompt.txt", "Choose target board> ")
    put(local, "ui/vs/en/menus/direct-reply-prompt.txt", "Choose reply parent> ")
    put(local, "ui/mash/en/notices/runtime-version.txt", "MASH build ${ITEM_TITLE}\n")
    put(local, "ui/mash/en/menus/online.txt", "Local online menu\n")
    put(local, "ui/mash/en/menus/online-prompt.txt", "Local online> ")
    assert (
        validate(
            runtime, ["--display-dir", str(standard), "--display-local-dir", str(local)]
        ).returncode
        == 0
    )

    board, members = root / "board", root / "members"
    options = [
        "--database-structured",
        str(root / "liner.sqlite"),
        "--help-dir",
        str(legacy),
        "--display-dir",
        str(standard),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,vs,net-cock,mash",
    ]
    with closing(Server(runtime, board, members=members, language="en", options=options)) as server:
        with closing(Raw(server.port)) as raw:
            auth(raw, "reader", True)
            raw.send(b"HELP READ\n")
            raw.expect(b"Legacy read @UNKNOWN@ ${USER_NAME}")
            raw.expect(b"END HELP")

    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN reader", b"> ")
        client.cmd(PASSWORD)
        assert b"No such visible topic." in client.cmd("TOPIC -D 123456")
        assert b"Local read for reader" in client.cmd("HELP READ")
        unread = client.cmd("HELP UNREAD")
        assert b"Legacy unread @UNKNOWN@ ${USER_NAME}" in unread, unread
        assert b"Local chat reference" in client.cmd("HELP TALK")
        assert b"Local chat reference" in client.cmd("HELP tAlK")
        assert b"Staff help fixture" not in client.cmd("HELP aDmIn")
        hidden = client.cmd("HELP ADMIN")
        assert (
            b"Administrator privileges are required." in hidden
            and b"Staff help fixture" not in hidden
        ), hidden
        client.cmd("CHAT", b"Chat> ")
        assert b"Local chat reference" in client.cmd("/HELP", b"Chat> ")
        client.cmd("//")
        client.cmd("POST editor fixture", b"Body > ")
        assert b"Local editor reference" in client.cmd("/?", b"Body > ")
        editor_prompt = b"Local lines> "
        assert b"Fixture line editor" in client.cmd("/EDITOR LINE", editor_prompt)
        initial = client.cmd("/M", editor_prompt)
        toggled = client.cmd("/M", editor_prompt)
        assert {re.search(rb"Fixture numbers (on|off)", out)[1] for out in (initial, toggled)} == {
            b"on",
            b"off",
        }
        client.cmd("\\", b"Fixture memo> ")
        client.cmd("/CANCEL", editor_prompt)
        client.cmd("0", b"cancel > ")
        client.cmd("wrong", b"Fixture retry> ")
        client.cmd("E", editor_prompt)
        assert b"Fixture beta editor" in client.cmd("/EDITOR BETA", b"Body > ")
        assert b"Fixture line editor" in client.cmd("/EDITOR LINE", editor_prompt)
        client.cmd("A", b"Body > ")
        client.cmd("original fixture ${USER_NAME} @RED@", b"Body > ")
        client.cmd("//", editor_prompt)
        before = client.cmd("E1", b"Body > ")
        assert b"Original 1 | original fixture ${USER_NAME} @RED@" in before, before
        client.cmd("original fixture revised", editor_prompt)
        client.cmd("U", b"Keep or replace> ")
        client.cmd("wrong", b"Choose Y or N> ")
        assert b"Receiving fixture lines" in client.cmd("N", b"Body > ")
        client.cmd("append fixture", b"Body > ")
        assert b"Fixture lines received" in client.until(editor_prompt)
        client.cmd("S", b"Find test text> ")
        matches = client.cmd("append", editor_prompt)
        plain = re.sub(rb"\x1b\[[0-9;]*m", b"", matches)
        assert b"Fixture matches 1" in plain and b"append fixture" in plain, matches
        listing = client.cmd("L", editor_prompt)
        assert b"original fixture revised" in listing and b"append fixture" in listing, listing
        client.cmd("/CANCEL")
        client.cmd("0")  # Leave the board before changing adapters.

        client.cmd("UI mmm", b"UI preference saved.")
        client.until(b"MAIN>> ")
        assert b"No such visible topic." in client.cmd("TOPIC -D 123456", b"MAIN>> ")
        rooms = client.cmd("talk", b"Rooms> ")
        assert b"Choose conference" in rooms and b"Room 1: General" in rooms, rooms
        assert b"Unknown room fixture" in client.cmd("999", b"Rooms> ")
        discussion = b"Discussion 1> "
        client.cmd("1", discussion)
        assert b"Inside conference 1" in client.cmd("/?", discussion)
        assert b"Line too long fixture" in client.cmd("x" * 513, discussion)
        assert b"Posted #1" in client.cmd("Literal @BOLD@ ${USER_NAME}", discussion)
        history = client.cmd("/r", discussion)
        assert b"Room 1 #1: Literal @BOLD@ ${USER_NAME}" in history, history
        client.cmd("/q", b"MAIN>> ")

        client.cmd("UI vs", b"UI preference saved.")
        client.until(b"VS> ")
        assert b"Local direct writing" in client.cmd("D", b"Direct> ")
        assert b"Local direct writing syntax" in client.cmd("H", b"Direct> ")
        client.cmd("R", b"Choose target board> ")
        client.cmd("#1", b"Choose reply parent> ")
        client.cmd("Q", b"Direct> ")
        client.cmd("Q", b"VS> ")

        # MASH can emit a prompt on entry and another after saving the preference.
        client.cmd("UI mash", b"UI preference saved.")
        client.until(b"MAIN>> ")
        for alias in ("v", "version"):
            reply = client.cmd(alias, b"MAIN>> ")
            assert b"MASH build Liner notes " in reply, (alias, reply)
        assert b"Local online menu" in client.cmd("6", b"Local online> ")
        client.cmd("3", b"Rooms> ")
        client.cmd("q", b"MAIN>> ")

        client.cmd("UI net-cock", b"UI preference saved.")
        client.until(b"Menu> ")
        client.cmd("MODE COMMAND", b"> ")
        assert b"Local command reference" in client.cmd("?", b"> ")
    print(
        "PASS: HELP and RAW compatibility, editor dialogs, conference, VS, MASH and NET-COCK overrides"
    )


def check_mail_admin_and_stock(runtime, root):
    board, members, admins, local = (
        root / name for name in ("board", "members", "admins", "local")
    )
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "recipient", "viewer"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
        payload = b"private draft attachment"
        digest = hashlib.sha256(payload).hexdigest()
        uploads = []
        for user, name in (
            ("operator", "draft-owned.bin"),
            ("operator", "discard.bin"),
            ("viewer", "viewer-owned.bin"),
        ):
            with closing(MailConnector("127.0.0.1", server.port, user, PASSWORD)) as transfer:
                ident = transfer.begin(len(payload), digest, name, "")
                transfer.write(ident, 0, payload)
                transfer.finish(ident)
                uploads.append(ident)
        owned, discard, foreign = uploads
    put(root, "admins", "1\n")
    with closing(
        Server(
            runtime, board, members=members, admins=admins, options=["--registration", "approval"]
        )
    ) as server:
        with closing(Raw(server.port)) as pending:
            pending.sock.settimeout(20)
            pending.send(b"REGISTER waiting\n")
            pending.expect(b"PASSWORD")
            pending.send((PASSWORD + "\n").encode())
            pending.expect(b"APPLICATION SAVED")

    assets = {
        "menus/mail-prompt.txt": "Local mailbox> ",
        "menus/mail-recipient.txt": "Local recipient> ",
        "menus/mail-subject.txt": "Local subject> ",
        "menus/mail-delete-confirm.txt": "Delete fixture #${ITEM_ID}> ",
        "menus/mail-date.txt": "Local mail date> ",
        "notices/mail-compose.txt": "Compose fixture\n",
        "notices/mail-sent.txt": "Sent fixture #${ITEM_ID}\n",
        "notices/mail-deleted.txt": "Removed mail fixture #${ITEM_ID}\n",
        "notices/mail-unavailable.txt": "Mail unavailable fixture\n",
        "notices/member-rights.txt": "Rights fixture ${ITEM_ID} level ${MEMBER_LEVEL} group ${ROW_GROUP}\n",
        "notices/member-suspended.txt": "Suspended fixture ${ITEM_ID}\n",
        "notices/member-resumed.txt": "Resumed fixture ${ITEM_ID}\n",
        "notices/member-removed.txt": "@IF APPLICATION_REJECTED@Rejected fixture ${ITEM_ID}\n@ENDIF@",
        "lists/applications-heading.txt": "Applications fixture\n",
        "lists/application-row.txt": "Applicant ${ITEM_ID}: ${ITEM_TITLE}\n",
        "reader/mail-draft-detail.txt": "Draft ${ITEM_ID}: ${ROW_RECIPIENT} ${ITEM_TITLE}\n",
        "reader/mail-draft-attachment.txt": "Draft file ${ITEM_ID}: ${ITEM_TITLE}\n",
        "notices/mail-attached.txt": "Attached fixture ${ITEM_ID}\n",
        "notices/mail-detached.txt": "Detached fixture ${ITEM_ID}\n",
        "notices/mail-attachment-dropped.txt": "Dropped fixture ${ITEM_ID}\n",
        "reader/application-heading.txt": "Review ${ITEM_ID}: ${ITEM_TITLE}\n",
        "reader/application-field.txt": "Field ${ROW_ACTION_LABEL}= ${ROW_DESCRIPTION}\n",
        "notices/application-updated.txt": "Updated review ${ITEM_ID}\n",
        "notices/admin-profile-saved.txt": "Updated profile ${ITEM_ID}\n",
        "reader/board-settings.txt": "Catalog ${ITEM_ID}/${ROW_PARENT_ID} ${ITEM_TITLE} ${ROW_BEFORE} ${ROW_AFTER}\n",
        "notices/board-updated.txt": "Updated catalog ${ITEM_ID}\n",
        "notices/sigop-updated.txt": "Updated SIGOP ${ITEM_ID}/${ROW_PARENT_ID}\n",
    }
    for path, data in assets.items():
        put(local, "ui/rtbbs/en/" + path, data)
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        ExitStack() as clients,
    ):

        def login(name):
            client = clients.enter_context(closing(Client(server.port)))
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
            return client

        admin, viewer = login("operator"), login("viewer")
        applicants = admin.cmd("APPLICATIONS")
        assert b"Applications fixture" in applicants and b"Applicant 4: waiting" in applicants, (
            applicants
        )
        denied = viewer.cmd("APPLICATIONS")
        assert b"Administrator privileges are required." in denied and b"waiting" not in denied, (
            denied
        )
        denied = viewer.cmd("LEVEL 2 5")
        assert (
            b"Administrator privileges are required." in denied and b"Rights fixture" not in denied
        ), denied
        assert b"Rights fixture 2 level 4 group -" in admin.cmd("LEVEL 2 4")
        assert b"Rights fixture 2 level 4 group 7" in admin.cmd("GROUP 2 7")
        assert b"Suspended fixture 2" in admin.cmd("SUSPEND 2")
        assert b"Resumed fixture 2" in admin.cmd("RESUME 2")
        assert b"Updated review 4" in admin.cmd(
            "APPLICATIONSET 4 SYSOPNOTE Private @BOLD@ ${ITEM_ID}"
        )
        assert b"Updated profile 4" in admin.cmd("APPLICATIONSET 4 MACHINE Fixture")
        detail = admin.cmd("APPLICATION 4")
        assert (
            b"Review 4: waiting" in detail
            and b"Field SYSOPNOTE= Private @BOLD@ ${ITEM_ID}" in detail
        ), detail
        denied = viewer.cmd("APPLICATION 4")
        assert b"Administrator privileges are required." in denied and b"Private" not in denied, (
            denied
        )
        assert b"Updated catalog 2" in admin.cmd("BOARDSET 2|1|all|member|Review board|Fixture")
        assert b"Catalog 2/1 Review board all member" in admin.cmd("BOARDINFO 2")
        assert b"Updated SIGOP 2/2" in admin.cmd("SIGOP 2 2")
        assert b"Updated SIGOP 2/0" in admin.cmd("SIGOP 2 NONE")
        assert b"Rejected fixture 4" not in admin.cmd("REJECT 4")
        assert b"Rejected fixture 4" in admin.cmd("REJECT 4 CONFIRM")

        mailbox = b"Local mailbox> "
        admin.cmd("MAIL", mailbox)
        admin.cmd("N", b"Local mail date> ")
        admin.cmd("/CANCEL", mailbox)
        admin.cmd("E", b"Local recipient> ")
        admin.cmd("recipient", b"Local subject> ")
        assert b"Compose fixture" in admin.cmd("Private fixture", b"Body > ")
        assert b"Mail unavailable fixture" in admin.cmd(f"/ATTACH {foreign}", b"Body > ")
        assert f"Attached fixture {owned}".encode() in admin.cmd(f"/ATTACH {owned}", b"Body > ")
        assert f"Detached fixture {owned}".encode() in admin.cmd(f"/DETACH {owned}", b"Body > ")
        admin.cmd(f"/ATTACH {owned}", b"Body > ")
        admin.cmd("Message body fixture", b"Body > ")
        preview = admin.cmd("/PREVIEW", b"Body > ")
        assert (
            f"Attached fixture {owned}".encode() in preview and b"Message body fixture" in preview
        ), preview
        assert b"Mail draft saved" in admin.cmd("/SAVE", mailbox)
        draft = admin.cmd("DRAFT", mailbox)
        assert (
            b"recipient Private fixture" in draft
            and f"Draft file {owned}: draft-owned.bin".encode() in draft
        ), draft
        denied = viewer.cmd("MAIL DRAFT", mailbox)
        assert b"Mail unavailable fixture" in denied and b"draft-owned.bin" not in denied, denied
        assert f"Dropped fixture {discard}".encode() in admin.cmd(
            f"DROP {discard} CONFIRM", mailbox
        )
        resume = admin.cmd("RESUME", b"Body > ")
        assert f"Draft file {owned}: draft-owned.bin".encode() in resume, resume
        assert b"Sent fixture #1" in admin.cmd(".", mailbox)
        denied = viewer.cmd("MAIL READ 1", mailbox)
        assert b"Mail unavailable fixture" in denied and b"Message body fixture" not in denied, (
            denied
        )
        admin.cmd("DELETE 1", b"Delete fixture #1> ")
        no = admin.cmd("N", mailbox)
        assert b"Removed mail fixture" not in no, no
        assert b"Message body fixture" in admin.cmd("READ 1", mailbox)
        admin.cmd("DELETE 1", b"Delete fixture #1> ")
        assert b"Removed mail fixture #1" in admin.cmd("Y", mailbox)

    with closing(Server(runtime, board, members=members, admins=admins, options=options)) as server:
        with closing(Raw(server.port)) as raw:
            auth(raw, "operator")
            raw.send(b"RIGHTS 2\n")
            raw.expect(b"RIGHTS 2 LEVEL 4 GROUPS 7 STATUS active")
            raw.send(b"BOARDINFO 2\n")
            raw.expect(b"BOARDSETTING 2|1|all|member|Review board|Fixture")
            raw.send(b"MAIL READ 1\n")
            raw.expect(b"MAIL ERROR unavailable")

    # Run the executable from an installed-style tree, with the old service
    # options and a sparse site override to test the shipped menu lookup.
    prefix = root / "stage"
    installed = prefix / "sbin" / Path(runtime).name
    installed.parent.mkdir(parents=True)
    shutil.copy2(runtime, installed)
    stock = prefix / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    online = "ui/mash/en/menus/online.txt"
    put(stock, online, "Installed online menu\n")
    install_options = [
        "--ui-policy",
        "FIXED",
        "--ui-default",
        "mash",
        "--ui-allow",
        "mash",
        "--display-local-dir",
        str(local),
    ]

    def mash_menu():
        server = Server(
            str(installed),
            board,
            members=members,
            menu=True,
            telnet=True,
            language="en",
            options=install_options,
        )
        try:
            with closing(Client(server.port)) as client:
                client.until(b"LOGIN>> ")
                client.cmd("LOGIN operator", b"Password> ")
                client.cmd(PASSWORD, b"MAIN>> ")
                rendered = client.cmd("6", b"OTHERS>> ")
                assert b"MAIN>> " in client.cmd(".", b"MAIN>> ")
                return rendered
        finally:
            server.close()

    # Without --display-dir the classic dialogs must also come from the staged
    # package. Give the two date prompts different labels to catch a mix-up.
    menus = "ui/rtbbs/en/menus"
    for path, label in (
        ("page-rows", "Stock rows> "),
        ("news-date", "Board date> "),
        ("mail-date", "Mail date> "),
        ("exit-confirm", "Stock disconnect> "),
    ):
        put(stock, f"{menus}/{path}.txt", label)
    rt_local = root / "classic-site"
    put(
        rt_local,
        "ui/rtbbs/en/messages.txt",
        "GUIDE_RT_ESC_GUIDE=Fixture terminal guide\nGUIDE_RT_GATEWAY_GUIDE=Fixture gateway guide\n",
    )
    rt_options = ["--display-local-dir", str(rt_local)]
    with (
        closing(
            Server(
                str(installed),
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=rt_options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN operator", b"> ")
        client.cmd(PASSWORD)
        assert b"Fixture gateway guide" in client.cmd("X")
        client.cmd("I")
        assert b"Fixture terminal guide" in client.cmd("2")
        client.cmd("4", b"Stock rows> ")
        client.cmd("/CANCEL")
        client.cmd("4", b"Stock rows> ")
        client.cmd("24")
        assert b"PAGER ON / SIZE" in client.cmd("D")
        client.cmd("4", b"Stock rows> ")
        client.cmd("0")
        assert b"PAGER OFF / SIZE" in client.cmd("D")
        client.cmd("MENU")
        client.cmd("B")
        client.cmd("N", b"Board date> ")
        client.cmd("/CANCEL")
        client.cmd("MENU")
        client.cmd("M", b"0 exit)> ")
        client.cmd("N", b"Mail date> ")
        client.cmd("/CANCEL", b"0 exit)> ")
        client.cmd("MENU")
        client.cmd("O", b"Stock disconnect> ")
        client.cmd("N")
    (stock / menus / "exit-confirm.txt").unlink()
    with (
        closing(
            Server(str(installed), board, members=members, menu=True, telnet=True, language="en")
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        assert b"menu file unavailable" in client.cmd("O")
        # A missing confirmation must leave the next command at the main menu.
        assert b"Liner notes " in client.cmd("V")

    assert b"Installed online menu" in mash_menu()
    (stock / online).unlink()
    assert b"menu file unavailable" in mash_menu()
    print(
        "PASS: RTBBS mail and member dialogs, RAW parity, installed stock menu and missing menu recovery"
    )


def check_numbered_categories_and_reports(runtime, root):
    board, members, admins, local = (
        root / name for name in ("board", "members", "admins", "local")
    )
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "viewer"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    put(root, "admins", "1\n")
    put(
        local,
        "ui/net-cock/en/menus/main.txt",
        "Chat ${NET_CHAT}; Join ${NET_JOIN}; Off ${NET_OFF}\n",
    )
    put(
        local,
        "ui/net-cock/en/menus/category-boards.txt",
        "${NET_RNALL}. Continuous mode\n${NET_BREAD}. Choose board\n0. Back\n",
    )
    put(local, "ui/rtbbs/en/reports/board-history-heading.txt", "Settings journal fixture\n")
    put(
        local,
        "ui/rtbbs/en/reports/board-history-row.txt",
        "#${ITEM_ID} by ${ROW_PARENT_ID} ${ROW_DATE} ${ROW_DESCRIPTION}\n",
    )
    put(
        local,
        "ui/rtbbs/en/reports/board-history-footer.txt",
        "@IF LIST_HAS_MORE@Continue ${LIST_NEXT}@ELSE@Journal end@ENDIF@\n",
    )
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
        "--ui-default",
    ]
    with closing(
        Server(
            runtime,
            board,
            members=members,
            admins=admins,
            menu=True,
            telnet=True,
            language="en",
            options=[*options, "net-cock", "--ui-allow", "net-cock"],
        )
    ) as server:
        for name, chat, join, off in (("operator", 6, 7, 9), ("viewer", 4, 5, 6)):
            with closing(Client(server.port)) as client:
                client.until(b"ID> ")
                assert b"NET-COCK | Sign in" in client.cmd("?", b"ID> ")
                client.cmd("LOGIN " + name, b"Password> ")
                client.cmd(PASSWORD, b"Menu> ")
                assert f"Chat {chat}; Join {join}; Off {off}".encode() in client.cmd("?", b"Menu> ")
                for number, entry in (
                    (1, b"3.  IDLIST"),
                    (2, b"6. Continuous mode"),
                    (3, b"4.  MBSET"),
                    (chat, b"2.  LLIST"),
                    (join, b"2.  NEWMEM"),
                ):
                    category = client.cmd(str(number), b"Menu> ")
                    assert entry in category, (name, number, category)
                    if number == 2:
                        assert category.index(b"6. Continuous mode") < category.index(
                            b"1. Choose board"
                        )
                        client.cmd("1", b"Board> ")
                        client.cmd("Q", b"Menu> ")
                        client.cmd("2", b"Menu> ")
                    client.cmd("0", b"Menu> ")

    with (
        closing(Server(runtime, board, members=members, admins=admins)) as server,
        closing(Raw(server.port)) as raw,
    ):
        auth(raw, "operator")
        for change in range(1, 10):
            raw.send(f"BOARDSET 2|1|all|member|Review {change}|Fixture\n".encode())
            raw.expect(b"BOARD UPDATED 2")
        raw.send(b"BOARDLOG\n")
        raw.expect(b"BOARDLOG")
        rows = [raw.line() for _ in range(8)]
        assert rows[0].startswith(b"BOARDCHANGE 9 1 ") and rows[0].endswith(b"Review 9|Fixture"), (
            rows
        )
        raw.expect(b"END NEXT 2")

    with closing(
        Server(
            runtime,
            board,
            members=members,
            admins=admins,
            menu=True,
            telnet=True,
            language="en",
            options=[*options, "rtbbs", "--ui-allow", "rtbbs"],
        )
    ) as server:
        for name in ("operator", "viewer"):
            with closing(Client(server.port)) as client:
                client.until()
                client.cmd("LOGIN " + name, b"> ")
                client.cmd(PASSWORD)
                journal = client.cmd("BOARDLOG")
                if name == "operator":
                    assert (
                        b"Settings journal fixture" in journal and b"Review 9|Fixture" in journal
                    ), journal
                    assert b"Continue 2" in journal and b"Review 1|Fixture" not in journal, journal
                    rest = client.cmd("+")
                    assert b"Review 1|Fixture" in rest and b"Journal end" in rest, rest
                else:
                    assert b"Administrator privileges are required." in journal, journal
                    assert (
                        b"Settings journal fixture" not in journal and b"Review" not in journal
                    ), journal


def check_activity_and_reading(runtime, root):
    board, members, catalog, admins, local = (
        root / name for name in ("board", "members", "catalog", "admins", "local")
    )
    put(root, "catalog", "1|0|all|member|Workshop\n")
    with closing(Server(runtime, board, members=members, catalog=catalog)) as server:
        for name in ("operator", "viewer", "delegate"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
                if name == "operator":
                    post(client, "Workshop article", "A line to save.")
        for _ in range(8):
            with closing(Raw(server.port)) as client:
                auth(client, "operator")
    put(root, "admins", "1\n")
    with closing(Server(runtime, board, members=members, catalog=catalog, admins=admins)) as seed:
        with closing(Raw(seed.port)) as client:
            auth(client, "operator")
            client.send(b"SIGOP 1 3\n")
            assert client.line() == b"SIGOP SET 1 3"
            client.send(b"BOARDOPTIONS 1 BOARD 1 0 0 12\n")
            assert client.line() == b"BOARD OPTIONS SAVED"
            from test_board import read

            for _ in range(9):
                read(client, 1)
    assets = {
        "erika-k/en/notices/board-selected.txt": "Selected ${ITEM_TITLE} (#${ITEM_ID})\n",
        "erika-k/en/lists/scan-order-row.txt": "Tour ${ITEM_TITLE} (#${ITEM_ID})\n",
        "mmm/en/notices/signed-in.txt": "Welcome fixture ${USER_NAME}\n",
        "ktbbs/en/notices/visible-articles.txt": "Available articles ${LIST_ROW_COUNT}\n",
        "ktbbs/en/notices/runtime-version.txt": "Station version ${ITEM_TITLE}\n",
        "ktbbs/en/menus/terminal-summary.txt": "Terminal ${LANGUAGE} ${TERM_COLUMNS}x${TERM_ROWS}\n",
        "wwiv/en/notices/runtime-version.txt": "WWIV build ${ITEM_TITLE}\n",
        "wwiv/en/menus/terminal-summary.txt": "WWIV terminal ${LANGUAGE} ${TERM_COLUMNS}x${TERM_ROWS}\n",
        "wwiv/en/reports/usertable-row.txt": "Today member ${REPORT_MEMBER} at ${REPORT_DATE} via ${REPORT_TRANSPORT} for ${REPORT_SECONDS}s\n",
        "erika-k/en/notices/previous-access.txt": "Last visit ${PREVIOUS_LOGIN}\n",
        "erika-k/en/systemnews.txt": "Station bulletin fixture\n",
        "erika-k/en/reports/usertable-row.txt": "Visit #${REPORT_CONNECTION} from ${REPORT_DATE} to ${REPORT_LOGOUT} via ${REPORT_TRANSPORT}\n",
        "net-cock/en/notices/runtime-version.txt": "NET version fixture ${ITEM_TITLE}\n",
        "vs/en/lists/news-target.txt": "VS target ${ITEM_ID}: ${ITEM_TITLE}\n",
        "vs/en/notices/runtime-version.txt": "VS info fixture ${ITEM_TITLE}\n",
        "mmm/en/notices/personal-file-usage.txt": "Used ${ITEM_SIZE} of ${LIST_SIZE_LIMIT} bytes\n",
        "rtbbs/en/reports/board-access-heading.txt": "Board access fixture ${LIST_PARENT}\n",
        "rtbbs/en/reports/board-access-row.txt": "Access ${ITEM_ID} by ${ROW_PARENT_ID}\n",
        "net-cock/en/notices/net-mode-saved.txt": "Mode saved fixture\n",
        "net-cock/en/notices/net-mode-usage.txt": "Mode usage fixture\n",
        "net-cock/en/lists/topic-row.txt": "Message ${ITEM_ID} by ${ROW_AUTHOR}: ${ROW_DESCRIPTION}\n",
        "wani-bbs/en/notices/password-current.txt": "Current fixture [${USER_NAME}]> @IF IS_MEMBER@@ENDIF@",
        "wani-bbs/en/notices/password-change-failed.txt": "Change rejected fixture\n",
        "wani-bbs/en/notices/signature-auto.txt": "Automatic signature fixture\n",
        "rtbbs/en/reports/userlog-heading.txt": "Event report fixture\n",
        "rtbbs/en/reports/userlog-row.txt": "Event ${REPORT_EVENT}, member ${REPORT_MEMBER}\n",
        "rtbbs/en/reports/usertable-heading.txt": "Session report ${REPORT_TIMEZONE}\n",
        "rtbbs/en/reports/usertable-row.txt": "Session ${REPORT_CONNECTION}, member ${REPORT_MEMBER} "
        "@IF REPORT_ONLINE@live@ELSE@${REPORT_LOGOUT}@ENDIF@\n",
        "rtbbs/en/reports/connection-footer.txt": "@IF LIST_HAS_MORE@More fixture ${LIST_NEXT}"
        "@ELSE@End fixture@ENDIF@\n",
        "rtbbs/en/reports/userstats.txt": "Usage for ${REPORT_MEMBER}: ${REPORT_COUNT} logins\n",
        "net-cock/en/reader/article-heading.txt": "Header ${ITEM_ID}: ${ITEM_TITLE} by ${ROW_AUTHOR} (${ITEM_SIZE} bytes)\n",
        "net-cock/en/lists/subscriptions-heading.txt": "NET subscriptions fixture\n",
        "net-cock/en/lists/subscription-row.txt": "Target ${ITEM_ID}: ${ITEM_TITLE}\n",
        "net-cock/en/reader/news-board.txt": "Scanning ${SCAN_POSITION}/${SCAN_TOTAL} #${ITEM_ID}\n",
        "wani-bbs/en/menus/directory-prompt.txt": "Location ${DIRECTORY_PATH}@IF IS_READING@ read@ENDIF@@IF IS_PAGES@ pages@ENDIF@"
        "@IF IS_DIRECTORY_INDEX@ index@ENDIF@> @IF IS_MEMBER@@ENDIF@",
        "wani-bbs/en/notices/management-failed.txt": "Management command unavailable fixture\n",
        "wani-bbs/en/notices/management-denied.txt": "Management restricted fixture\n",
        "wani-bbs/en/reports/management-line.txt": "Report ${MANAGEMENT_LINE}@IF MANAGEMENT_LINE_END@\n@ENDIF@",
        "wani-bbs/en/menus/sign-in.txt": "Public welcome fixture\n",
        "wani-bbs/en/menus/boards.txt": "Board directory fixture\n",
        "wani-bbs/en/reader/sequence-position.txt": "Window fixture ${SEQUENCE_AT}\n",
        "wani-bbs/en/lists/subscription-row.txt": "Subscribed fixture ${ITEM_ID} ${ITEM_TITLE}\n",
        "wani-bbs/en/notices/personal-file-replaced.txt": "Saved excerpt fixture\n",
        "wani-bbs/en/notices/personal-file-size.txt": "Excerpt bytes ${ITEM_SIZE}"
        "@IF LIST_DETAIL@ of ${LIST_SIZE_LIMIT}@ENDIF@\n",
    }
    for path, content in assets.items():
        put(local, "ui/" + path, content)

    put(
        local,
        "common/en/reports/userstats.txt",
        "Account ${REPORT_MEMBER} has ${REPORT_COUNT} logins\n",
    )
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
    ]

    def terminal(ui):
        return Server(
            runtime,
            board,
            members=members,
            catalog=catalog,
            admins=admins,
            menu=True,
            telnet=True,
            language="en",
            options=[*options, "--ui-default", ui, "--ui-allow", ui],
        )

    with closing(terminal("rtbbs")) as server:
        for name, member in (("operator", 1), ("viewer", 2)):
            with closing(Client(server.port)) as client:
                client.until()
                client.cmd("LOGIN " + name, b"> ")
                client.cmd(PASSWORD)
                access = client.cmd("BOARDACCESS 1")
                if member == 1:
                    assert b"Board access fixture 1" in access and b"Access 1 by 1" in access, (
                        access
                    )
                    assert b"Access 1 by 1" in client.cmd("+")
                else:
                    assert (
                        b"Administrator privileges are required." in access
                        and b"fixture" not in access
                    ), access
                log = client.cmd("USERLOG")
                assert b"Event report fixture" in log and f", member {member}".encode() in log, log
                sessions = client.cmd("USERTABLE")
                assert (
                    b"Session report" in sessions and f", member {member} live".encode() in sessions
                ), sessions
                usage = client.cmd("USERSTATS")
                assert f"Usage for {member}: ".encode() in usage and b" logins" in usage, usage
                if member == 1:
                    for command, marker in (
                        ("USERLOG ALL", b"Event "),
                        ("USERTABLE ALL", b"Session "),
                    ):
                        first = client.cmd(command)
                        assert re.search(rb"More fixture [1-9]\d*", first), first
                        next_page = client.cmd("+")
                        entries = rb"(?m)^" + marker + rb"(\d+), member"
                        assert re.search(entries, next_page), next_page
                        assert not (
                            set(re.findall(entries, first)) & set(re.findall(entries, next_page))
                        )
                    assert b"Usage for 0:" in client.cmd("USERSTATS ALL")
                else:
                    for command in ("USERLOG", "USERTABLE", "USERSTATS"):
                        for scope in ("ALL", "1"):
                            denied = client.cmd(f"{command} {scope}")
                            assert b"Administrator privileges are required." in denied, denied
                            assert b"fixture" not in denied and b"Usage for" not in denied, denied

    # WWIV's L uses today's session page. Ordinary members see their own rows,
    # and SYSOP's L + continues the all-member page.
    from test_wwiv_ui import login as wwiv_login

    wwiv_prompt = b"][Workshop]: "
    with closing(terminal("wwiv")) as server:
        for name in ("viewer", "operator"):
            with closing(Client(server.port)) as client:
                wwiv_login(client, name, wwiv_prompt)
                info = client.cmd("I", wwiv_prompt)
                assert info.index(b"WWIV build Liner notes ") < info.index(b"WWIV terminal ")
                page = client.cmd("L", wwiv_prompt)
                rows = re.findall(
                    rb"(?m)^Today member (\d+) at \d\d:\d\d:\d\d via \w+ for \d+s", page
                )
                if name == "viewer":
                    assert set(rows) == {b"2"}, page
                else:
                    assert len(rows) == 8 and b"2" in rows, page
                    assert b"Today member " in client.cmd("L +", wwiv_prompt)

    from test_erika_k_ui import login as erika_login

    with closing(terminal("erika-k")) as server, closing(Client(server.port)) as client:
        _, welcome = erika_login(client, "operator")
        assert re.search(rb"Last visit \d{4}/\d\d/\d\d \d\d:\d\d", welcome), welcome
        assert b"Station bulletin fixture" in welcome, welcome
        page = client.cmd("V", b"MAIN> ")
        assert len(re.findall(rb"(?m)^Visit #\d+ from ", page)) == 8, page
        assert re.search(rb" to - via TELNET", page), page
        assert b"Visit #" in client.cmd("V +", b"MAIN> ")

        client.cmd("ASET 1", b"MAIN> ")
        assert b"Tour Workshop (#1)" in client.cmd("ASET", b"MAIN> ")
        client.cmd("BM", b"BOARD> ")
        assert b"Selected Workshop (#1)" in client.cmd("1", b"BOARD> ")

    with closing(terminal("ktbbs")) as server, closing(Client(server.port)) as client:
        client.until(b"User ID > ")
        client.cmd("viewer", b"Password> ")
        client.cmd(PASSWORD, b"MAIN> ")
        assert b"Station version Liner notes " in client.cmd("Y", b"MAIN> ")
        assert re.search(rb"Terminal en [0-9]+x[0-9]+", client.cmd("#", b"MAIN> "))
        client.cmd("R 1", b"READ> ")
        assert b"Available articles 1" in client.cmd("#", b"READ> ")

    for profile, gate, prompt, command, marker in (
        ("mmm", b"LOGIN>> ", b"MAIN>> ", "pfile", b"Used 0 of 10240 bytes"),
        ("vs", b"VS ID> ", b"VS> ", "I", b"VS info fixture Liner notes "),
    ):
        with closing(terminal(profile)) as server, closing(Client(server.port)) as client:
            client.until(gate)
            client.cmd("LOGIN viewer", b"Password> ")
            welcome = client.cmd(PASSWORD, prompt)
            if profile == "mmm":
                assert b"Welcome fixture viewer" in welcome, welcome
            assert marker in client.cmd(command, prompt)
            if profile == "vs":
                assert marker in client.cmd("_", prompt)
                client.cmd("B", b"Tree> ")
                targets = client.cmd("*", b"Tree> ")
                assert targets.count(b"VS target 1: Workshop") == 1, targets

    with closing(terminal("net-cock")) as server, closing(Client(server.port)) as client:
        client.until(b"ID> ")
        client.cmd("LOGIN viewer", b"Password> ")
        client.cmd(PASSWORD, b"Menu> ")
        client.cmd("2", b"Menu> ")
        client.cmd("1", b"Board> ")
        client.cmd("1", b"Read> ")
        header = client.cmd("1", b"Read> ")
        assert (
            b"Header 1: Workshop article by operator" in header and b"A line to save." not in header
        ), header
        client.cmd("Q", b"Menu> ")
        assert b"Mode saved fixture" in client.cmd("MODE COMMAND", b"> ")
        assert b"Mode usage fixture" in client.cmd("MODE", b"> ")
        usage = client.cmd("USTAT", b"> ")
        assert re.search(rb"Account 2 has [1-9]\d* logins", usage), usage
        assert b"NET version fixture Liner notes " in client.cmd("VERSION", b"> ")
        client.cmd("TOPIC -W Literal ${USER_NAME}", b"> ")
        topic = client.cmd("TOPIC ALL", b"> ")
        assert b"Message 1 by viewer: Literal ${USER_NAME}" in topic, topic
        client.cmd("BSET 1 Y", b"> ")
        subscriptions = client.cmd("BSET LIST", b"> ")
        assert subscriptions.index(b"NET subscriptions fixture") < subscriptions.index(
            b"Target 1: Workshop"
        )
        scan = client.cmd("RNALL N", b"> ")
        assert b"Scanning 1/1 #1" in scan and b"A line to save." in scan, scan

    with closing(terminal("wani-bbs")) as server, closing(Client(server.port)) as client:
        client.until(b"Login> ")
        assert b"Public welcome fixture" in client.cmd("?", b"Login> ")
        client.cmd("login viewer", b"Password> ")
        assert b"Location /> " in client.cmd(PASSWORD, b"/> ")
        client.cmd("signature -e", b"Editor> ")
        client.cmd("U", b"Text> ")
        client.cmd("Signature ${USER_NAME}", b"Text> ")
        client.cmd(".", b"Editor> ")
        saved = client.cmd("W", b"/> ")
        assert b"Signature saved." in saved, saved
        enabled = client.cmd("signature -a", b"/> ")
        assert b"Automatic signature fixture" in enabled and b"Signature ${USER_NAME}" in enabled, (
            enabled
        )
        secret = client.cmd("passwd", b"[]> ")
        assert b"Current fixture []> " in secret and b"viewer" not in secret, secret
        client.cmd(PASSWORD, b"New password> ")
        client.cmd("temporary-value-123", b"Confirm password> ")
        rejected = client.cmd("different-value-456", b"/> ")
        assert b"Change rejected fixture" in rejected and b"different-value-456" not in rejected, (
            rejected
        )
        for old, new in ((PASSWORD, "temporary-value-123"), ("temporary-value-123", PASSWORD)):
            # SessionCore throttles credential changes for one second after login or a change.
            time.sleep(1.1)
            client.cmd("passwd", b"Current fixture []> ")
            client.cmd(old, b"New password> ")
            client.cmd(new, b"Confirm password> ")
            changed = client.cmd(new, b"/> ")
            assert b"Password changed." in changed and new.encode() not in changed, changed
        assert b"Management restricted fixture" in client.cmd("manage", b"/> ")
        client.cmd("b", b"/board> ")
        assert b"Board directory fixture" in client.cmd("?", b"/board> ")
        client.cmd("cd /", b"/> ")
        assert b"Window fixture" in client.cmd("seqset", b"/> ")
        client.cmd("b #1", b"/board/1> ")
        client.cmd("S", b"/board/1> ")
        assert b"Subscribed fixture 1 Workshop" in client.cmd("subscriptions", b"/board/1> ")
        client.cmd("1", b"/board/1 read> ")
        assert b"Saved excerpt fixture" in client.cmd("S", b"/board/1 read> ")
        assert b"Excerpt bytes" in client.cmd("files", b"/board/1 read> ")
        assert b"A line to save." in client.cmd("type", b"/board/1 read> ")

    with closing(terminal("wani-bbs")) as server, closing(Client(server.port)) as admin:
        admin.until(b"Login> ")
        admin.cmd("login operator", b"Password> ")
        admin.cmd(PASSWORD, b"/> ")
        management = admin.cmd("manage", b"/system/manage> ")
        assert b"approve USER" in management and b"Location /system/manage> " in management, (
            management
        )
        info = admin.cmd("info 1", b"/system/manage> ")
        assert b"Report " in info and b"Workshop" in info, info

    with closing(terminal("wani-bbs")) as server, closing(Client(server.port)) as delegate:
        delegate.until(b"Login> ")
        delegate.cmd("login delegate", b"Password> ")
        delegate.cmd(PASSWORD, b"/> ")
        delegate.cmd("b #1", b"/board/1> ")
        menu = delegate.cmd("manage", b"/system/manage> ")
        assert b"inspect NOTE" in menu and b"approve USER" not in menu, menu
        denied = delegate.cmd("member 1", b"/system/manage> ")
        assert b"Management command unavailable fixture" in denied and b"Report " not in denied, (
            denied
        )


defaults = Path(__file__).resolve().parents[1] / "resources" / "default"


# Check the shipped notice translations at each scope, including dialogs
# reached only by particular UI modes.
def notice_keys(path):
    return {
        line.partition("=")[0]
        for line in path.read_text(encoding="utf-8").splitlines()
        if line.startswith("GUIDE_")
    }


def check_notice_translations():
    guide_ids = guide_names()
    seen = set()
    for filename in ("messages.txt", "errors.txt"):
        for catalog in defaults.glob("**/en/" + filename):
            en_ids = notice_keys(catalog)
            assert en_ids == notice_keys(catalog.parent.parent / "ja" / filename), catalog
            seen.update(en_ids)
    assert guide_ids == seen, sorted(guide_ids ^ seen)


def check_custom_panels(runtime, root):
    board, members, site = root / "board", root / "members", root / "site"
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as raw,
    ):
        auth(raw, "visitor", True)
    profiles = (
        ("mmm", "main", b"MAIN>> "),
        ("ktbbs", "kt-main", b"MAIN> "),
        ("big-model", "big-main", b"BIG> "),
    )
    for profile, panel, _ in profiles:
        items = "-~Actions\n" if profile == "ktbbs" else ""
        put(site, f"ui/{profile}/en/panels/{panel}.txt", f"Local {profile}\n{items}H~Commands\n")
    put(
        site,
        "ui/mmm/en/lists/topic-entry.txt",
        "Local topic #${ITEM_ID} from ${ROW_AUTHOR}: ${ROW_DESCRIPTION}\n",
    )
    put(site, "ui/mmm/en/panels/mail.txt", "Site mailbox\nL~Messages\n")
    for use_standard in (False, True):
        options = [
            "--display-local-dir",
            str(site),
            "--ui-policy",
            "MEMBERS",
            "--ui-default",
            "rtbbs",
            "--ui-allow",
            "rtbbs,mmm,ktbbs,big-model",
        ]
        if use_standard:
            options.extend(["--display-dir", str(defaults)])
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=options,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until()
            resize(client, 80, 24)
            client.cmd("LOGIN visitor", b"> ")
            client.cmd(PASSWORD)
            for profile, _, prompt in profiles:
                reply = client.cmd(f"UI {profile}", prompt)
                if f"Local {profile}".encode() not in reply:
                    reply = client.cmd("?", prompt)
                assert f"Local {profile}".encode() in reply and b"Commands" in reply, reply
                if profile == "mmm":
                    client.cmd("TOPIC -W Keep ${ITEM_ID} literal", b"Topic posted.\r\n")
                    client.until(prompt)
                    topic = client.cmd("TOPIC ALL", b"from visitor: Keep ${ITEM_ID} literal")
                    assert b"Local topic #" in topic, topic
                    client.until(prompt)
                    reply = client.cmd("mail", b"MAIL>> ")
                    if b"Site mailbox" not in reply:
                        reply = client.cmd("?", b"MAIL>> ")
                    assert b"Site mailbox" in reply and b"Messages" in reply, reply
                    client.cmd("/", prompt)
            client.cmd("UI rtbbs", b"] > ")


def check_classic_reading_guides(runtime, root):
    board, members, local = (root / name for name in ("notes", "members", "local"))
    assets = {
        "notices/signed-in": "Signed in as ${ITEM_TITLE}",
        "lists/base-note-row": "Note ${ITEM_ID}: ${ITEM_TITLE} (${ROW_REPLIES} replies)",
        "lists/actions-read-article": "Read by number@IF LIST_HAS_MORE@ or next page@ENDIF@",
        "reader/article-heading": "Article ${ITEM_ID} by ${ROW_AUTHOR}: ${ITEM_TITLE}",
        "reader/article-actions": "End of article ${ITEM_ID}",
        "editor/draft-guide": "Draft editing commands",
        "reader/preview-heading": "Preview: ${ITEM_TITLE}",
        "reader/preview-actions": "Back to draft",
    }
    for name, text in assets.items():
        put(local, "ui/rtbbs/en/" + name + ".txt", text + "\n")
    put(
        local,
        "ui/rtbbs/en/messages.txt",
        "GUIDE_RT_RESULT_LIST=Article count: ${LIST_QUERY}\n"
        "GUIDE_RT_RESULT_LIST_ROW=Number ${ITEM_ID}: ${ITEM_TITLE}\n"
        "GUIDE_RT_RESULT_BYE=Signed off\n",
    )
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "reader", create=True)
        number = post(client, "Title ${ITEM_ID}", "Literal @RESET@ ${ROW_AUTHOR}")
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=["--display-local-dir", str(local)],
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN reader", b"> ")
        assert b"Signed in as reader" in client.cmd(PASSWORD)
        client.cmd("PAGER OFF")
        listing = client.cmd("LIST")
        assert b"Article count: 1" in listing and b"Number 1: Title ${ITEM_ID}" in listing, listing
        assert b"Read by number\r\n" in listing and b"or next page" not in listing, listing
        notes = client.cmd("NOTES")
        assert b"Note 1: Title ${ITEM_ID} (0 replies)" in notes, notes
        article = client.cmd(f"READ {number}")
        assert b"Article 1 by reader: Title ${ITEM_ID}" in article, article
        assert b"Literal @RESET@ ${ROW_AUTHOR}" in article and b"End of article 1" in article, (
            article
        )
        client.cmd("POST Draft title", b"Body > ")
        client.cmd("Unpublished ${ITEM_ID}", b"Body > ")
        preview = client.cmd("/PREVIEW", b"Body > ")
        assert (
            b"Preview: Draft title" in preview
            and b"Unpublished ${ITEM_ID}" in preview
            and b"Back to draft" in preview
        ), preview
        lines = client.cmd("/LINES", b"Body > ")
        assert b"Draft editing commands" in lines, lines
        client.cmd("/CANCEL")
        client.cmd("QUIT", b"Signed off\r\n")


def check_station_text(runtime, root):
    names = ("banner", "welcome", "systemnews", "birthday", "sysinfo", "goodbye")
    board, members, legacy = (root / name for name in ("board", "members", "legacy"))
    legacy.mkdir()
    options = [
        "--banner",
        str(legacy / "banner.txt"),
        "--login-text-dir",
        str(legacy),
        "--sysinfo",
        str(legacy / "sysinfo.txt"),
        "--goodbye",
        str(legacy / "goodbye.txt"),
    ]
    with closing(Server(runtime, board, members=members)) as server:
        for user in ("readeren", "readerja"):
            with closing(Raw(server.port)) as client:
                auth(client, user, create=True)
                client.send(
                    (
                        "PROFILESET BIRTHDAY 2000-" + time.strftime("%m-%d", time.gmtime()) + "\n"
                    ).encode()
                )
                client.expect(b"PROFILE SAVED")

    def stock(lang):
        return {
            name: (defaults / "common" / lang / (name + ".txt"))
            .read_text(encoding="utf-8")
            .strip()
            .replace("${BBS_NAME}", "Liner Notes BBS")
            .encode()
            for name in names
        }

    def visit(lang, expected, extra=()):
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    menu=True,
                    telnet=True,
                    language=lang,
                    options=[*options, *extra],
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            first = client.until()
            client.cmd("LOGIN reader" + lang, b"> ")
            logged_in = client.cmd(PASSWORD)
            info = client.cmd("S")
            client.send(b"QUIT\r\n")
            bye = client.buf + b"".join(iter(lambda: client.sock.recv(8192), b""))
            for name, packet in zip(names, (first, first, first, logged_in, info, bye)):
                if expected[name]:
                    assert expected[name] + b"\r\n" in packet, (lang, name, packet)
                else:
                    assert stock(lang)[name] not in packet, (lang, name, packet)
            assert expected["birthday"] not in first, first

    for lang in ("en", "ja"):
        visit(lang, stock(lang))
    literal = {name: (name + " @UNKNOWN@ ${BBS_NAME}").encode() for name in names}
    for name, value in literal.items():
        put(legacy, name + ".txt", value + b"\n")
    visit("en", literal)
    local = root / "local"
    for name in names:
        put(local, "common/en/" + name + ".txt", "custom " + name + " ${BBS_NAME}\n")
    visit(
        "en",
        {name: ("custom " + name + " Liner Notes BBS").encode() for name in names},
        ["--display-local-dir", str(local)],
    )
    for name in names:
        put(legacy, name + ".txt", b"")
    visit(
        "en",
        {name: stock("en")[name] if name in ("birthday", "sysinfo") else b"" for name in names},
    )


def check_hourly_greetings(runtime, root):
    board, members, legacy, local = (
        root / name for name in ("board", "members", "legacy", "local")
    )
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "morning", create=True)

    def visit(language, *extra):
        options = ["--login-text-dir", str(legacy), "--timezone", "UTC", *extra]
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    menu=True,
                    telnet=True,
                    language=language,
                    options=options,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            before = client.until() + client.cmd("LOGIN morning", b"> ")
            assert b"Hour fixture" not in before and b"Legacy hour" not in before, before
            return client.cmd(PASSWORD)

    put(legacy, "greeting-23.txt", "Legacy hour @RED@ ${USER_NAME}\n")
    literal = b"Legacy hour @RED@ ${USER_NAME}\r\n"
    assert literal in visit("en")
    # A single late-night definition covers the whole day, including the next morning.
    put(local, "common/en/greeting-23.txt", "Hour fixture @IF IS_MEMBER@${USER_NAME}@ENDIF@\n")
    put(local, "common/en/greeting-00.txt", b"\xef\xbb\xbf")
    put(local, "common/en/greeting-12.txt", b"")
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    packet = visit("en", *options)
    assert packet.count(b"Hour fixture morning\r\n") == 1 and literal not in packet, packet
    put(local, "ui/rtbbs/en/greeting-01.txt", "Hour fixture UI ${USER_NAME}\n")
    packet = visit("en", *options)
    assert b"Hour fixture UI morning\r\n" in packet and b"Hour fixture morning" not in packet, (
        packet
    )

    def expected(language, hour):
        start = 6 if 6 <= hour < 12 else 12 if 12 <= hour < 18 else 18
        path = defaults / "common" / language / f"greeting-{start:02}.txt"
        return path.read_text(encoding="utf-8").strip().encode() + b"\r\n"

    for language in ("ja", "en"):
        before = time.gmtime().tm_hour
        packet = visit(language, "--display-dir", str(defaults))
        after = time.gmtime().tm_hour
        assert expected(language, before) in packet or expected(language, after) in packet, packet
        assert literal not in packet, packet
    put(legacy, "greeting-23.txt", b"")
    quiet = visit("en")
    assert b"Legacy hour" not in quiet and b"Good morning." not in quiet, quiet
    assert b"Good afternoon." not in quiet and b"Good evening." not in quiet, quiet
    put(local, "common/en/greeting-17.txt", "Hour fixture\n@UNKNOWN@\n")
    result = validate(runtime, ["--display-local-dir", str(local)])
    assert result.returncode == 2 and b"greeting-17.txt:2" in result.stderr, result.stderr


def check_resource_precedence(runtime, root, local, options, interactive):
    missing = validate(runtime, ["--display-local-dir", str(root / "missing")])
    assert missing.returncode == 2 and b"directory is missing or unsafe" in missing.stderr, missing
    check_validation_mode(runtime, options)
    checked = validate(runtime, options)
    assert checked.returncode == 0, checked.stderr
    ja = connect(runtime, [*options, *interactive])
    assert b"standard UI Japanese\r\n" in ja and b"local common Japanese" not in ja, ja
    assert b"RTBBS Liner Notes BBS 001\r\npublic\r\n" in ja, ja
    assert b"admin" not in ja and b"different UI" not in ja and b"\x1b" not in ja, ja
    color = connect(runtime, [*options, *interactive, "--display-ansi"])
    assert b"\x1b[96mRTBBS Liner Notes BBS 001\x1b[0m" in color, color
    en = connect(runtime, [*options, *interactive, "--lang", "en"])
    assert b"common English\r\n" in en and b"English fallback menu\r\n" in en, en
    raw = connect(runtime, [*options, "--display-ansi"], interactive=False)
    assert raw == b"RTBBS-PROBE 1\r\nPONG\r\n", raw

    put(local, "ui/rtbbs/ja/banner.txt", "local UI Japanese\n")
    ja = connect(runtime, [*options, *interactive])
    assert b"local UI Japanese\r\n" in ja and b"standard UI Japanese" not in ja, ja
    (local / "ui/rtbbs/ja/menus/main.txt").unlink()
    ja = connect(runtime, [*options, *interactive])
    assert b"English fallback menu" in ja and b"different UI" not in ja, ja


def check_member_news(runtime, root, local, options):
    put(
        local,
        "ui/rtbbs/en/systemnews.txt",
        "@IF IS_MEMBER@Signed in as ${USER_NAME}@ELSE@Guest news@ENDIF@\n",
    )
    server = Server(
        runtime,
        root / "board",
        members=root / "members",
        telnet=True,
        menu=True,
        language="en",
        options=options,
    )
    client = Client(server.port)
    try:
        assert b"Guest news" in client.until()
        client.send(b"REGISTER alice\r\nexample-test-only-4812\r\n")
        member = client.until()
        assert b"Signed in as alice" in member and b"Guest news" not in member, member
        assert b"example-test-only-4812" not in client.wire
    finally:
        client.close()
        server.close()


def check_custom_ui_selection(runtime, root, local, options):
    profiles, prompts = PROFILES, PROMPTS
    for name in profiles:
        put(
            local,
            f"ui/{name}/en/menus/main.txt",
            f"Custom menu [{name}] @IF HAS_MAIL@mail-enabled@ELSE@mail-disabled@ENDIF@\n",
        )
    put(
        local,
        "common/en/menus/ui-selection.txt",
        "Chooser: ${UI_NAME} / ${UI_POLICY} / ${DEFAULT_UI}\n",
    )
    switch = ["--ui-policy", "MEMBERS", "--ui-allow", ",".join(profiles)]
    server = Server(
        runtime,
        root / "board",
        members=root / "members",
        telnet=True,
        menu=True,
        language="en",
        options=[*options, *switch, "--disable", "mail"],
    )
    client = Client(server.port)
    try:
        client.until()
        client.cmd("LOGIN alice", b"> ")
        client.cmd("example-test-only-4812", prompts[0])
        assert b"Custom menu [rtbbs] mail-disabled\r\n" in client.cmd("MENU")
        for index, (name, prompt) in enumerate(zip(profiles[1:], prompts[1:]), 2):
            response = client.cmd(f"UI {index}", b"UI preference saved.") + client.until(prompt)
            assert f"Custom menu [{name}] mail-disabled\r\n".encode() in response, response
            assert b"mail-enabled" not in response
            chooser = client.cmd("UI", prompt)
            assert f"Chooser: {name} / MEMBERS / rtbbs".encode() in chooser, chooser
            assert b"erika-k" in chooser, chooser
            client.cmd("UI CANCEL", prompt)
    finally:
        client.close()
        server.close()
    return switch


def check_locale_change(runtime, root, local, options, interactive, switch):
    put(local, "languages.txt", "de-AT\n")
    put(local, "common/de/banner.txt", "Parent language banner\n")
    put(
        local,
        "common/de/messages.txt",
        "LANGUAGE_CHANGED=Selected ${LANGUAGE}\nLANGUAGE_ERROR=Unavailable language\n",
    )
    put(local, "ui/rtbbs/de-AT/menus/main.txt", "Austrian main ${LANGUAGE}\n")
    put(local, "ui/rtbbs/de-AT/menus/settings.txt", "Austrian settings\n")
    put(local, "ui/rtbbs/de/help/index.txt", "Parent help\n")
    put(local, "ui/mmm/de/menus/main.txt", "MMM parent locale ${LANGUAGE}\n")
    put(local, "ui/mmm/de/menus/settings.txt", "MMM settings parent locale\n")
    at = connect(runtime, [*options, *interactive, "--lang", "DE-at"])
    assert b"Parent language banner\r\n" in at and b"Austrian main de-AT\r\n" in at, at
    invalid = subprocess.run(
        [runtime, *options, "--lang", "../de", "0"], capture_output=True, timeout=5
    )
    assert invalid.returncode == 2 and b"invalid --lang" in invalid.stderr, invalid

    server = Server(
        runtime,
        root / "locale-board",
        members=root / "locale-members",
        telnet=True,
        menu=True,
        language="en",
        options=[*options, *switch],
    )
    client = Client(server.port)
    try:
        client.until()
        assert b"LANG LIST ja en de-AT\r\n" in client.cmd("LANG LIST")
        assert b"ERR login required\r\n" in client.cmd("LANG SAVE")
        client.send(b"REGISTER localeuser\r\nexample-locale-test-1933\r\n")
        client.until()
        assert b"Selected de-AT\r\n" in client.cmd("LANG DE-at")
        assert b"LANG SAVED de-AT\r\n" in client.cmd("LANG SAVE")
        assert b"Unavailable language\r\n" in client.cmd("LANG ../en")
        assert b"Austrian settings\r\n" in client.cmd("I")
        assert b"Parent help\r\n" in client.cmd("HELP")
        client.cmd("MENU")
        changed = client.cmd("UI mmm", b"UI preference saved.") + client.until(b"MAIN>> ")
        assert b"MMM parent locale de-AT\r\n" in changed, changed
        settings = client.cmd("term", b"TERM>> ")
        assert b"MMM settings parent locale\r\n" in settings, settings
        assert b"LANG LIST ja en de-AT\r\n" in client.cmd("lang list", b"TERM>> ")
    finally:
        client.close()
        server.close()


def check_saved_locale(runtime, root, options, switch):
    server = Server(
        runtime,
        root / "locale-board",
        members=root / "locale-members",
        telnet=True,
        menu=True,
        language="en",
        options=[*options, *switch],
    )
    client = Client(server.port)
    try:
        client.until()
        client.cmd("LOGIN localeuser", b"> ")
        client.cmd("example-locale-test-1933", b"MAIN>> ")
        assert b"MMM parent locale de-AT\r\n" in client.cmd("?", b"MAIN>> ")
    finally:
        client.close()
        server.close()


def check_bad_translations(runtime, local, options):
    put(local, "languages.txt", "de-AT\nde-at\n")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"languages.txt:2: duplicate" in rejected.stderr, rejected
    put(local, "languages.txt", "de-AT\n")
    put(local, "common/de/messages.txt", "LANGUAGE_CHANGED=value\nLANGUAGE_CHANGED=duplicate\n")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"messages.txt:2: duplicate" in rejected.stderr, rejected
    for key, template in (
        ("ACTIVE", "no ID"),
        ("RESERVED", "$${ISSUED_ID}"),
        ("PENDING", "${ISSUED_ID:L3}"),
        ("ACTIVE", "@IF AUTO_ID@${ISSUED_ID}@ENDIF@"),
    ):
        put(local, "common/de/messages.txt", f"GUIDE_REG_{key}={template}\n")
        rejected = validate(runtime, options)
        assert rejected.returncode == 2 and b"messages.txt:1:" in rejected.stderr, rejected
    put(local, "common/de/messages.txt", "GUIDE_REG_PENDING=${ISSUED_ID} pending\n")
    assert validate(runtime, options).returncode == 0
    put(local, "common/de/messages.txt", "LANGUAGE_CHANGED=Selected ${LANGUAGE}\n")


def check_invalid_resource_fallbacks(runtime, standard, local, options, interactive):
    put(local, "common/en/banner.txt", b"line\n\x1b]52;test\a")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"banner.txt:2:" in rejected.stderr, rejected
    fallback = connect(runtime, [*options, *interactive])
    assert b"standard UI Japanese\r\n" in fallback, fallback
    assert b"local UI Japanese" not in fallback and b"English fallback menu" not in fallback, (
        fallback
    )
    optional = connect(runtime, [*options, *interactive, "--lang", "de-AT"])
    assert b"common English\r\n" in optional and b"Austrian main" not in optional, optional
    put(standard, "common/en/banner.txt", "@UNKNOWN@")
    legacy = connect(runtime, [*options, *interactive])
    assert b"legacy @IF DO_NOT_PARSE@ ${LITERAL}\r\n" in legacy, legacy
    assert b"standard UI Japanese" not in legacy, legacy
    put(standard, "common/en/banner.txt", "common English\n")


def check_unsafe_resource_files(runtime, root, local, options):
    (local / "common/en/banner.txt").unlink()
    (local / "common/en/banner.txt").symlink_to(root / "legacy.txt")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"unsafe file" in rejected.stderr, rejected
    (local / "common/en/banner.txt").unlink()
    os.mkfifo(local / "common/en/banner.txt")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"unsafe file" in rejected.stderr, rejected


def run(runtime):
    check_notice_translations()
    with tempfile.TemporaryDirectory(prefix="ln-classic-reading-guides-") as folder:
        check_classic_reading_guides(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-hourly-greetings-") as folder:
        check_hourly_greetings(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-station-text-") as folder:
        check_station_text(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-panel-override-") as folder:
        check_custom_panels(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-panel-syntax-") as folder:
        site = Path(folder)
        panel = "ui/mmm/en/panels/mail.txt"
        for body in ("Mail\n${USER_NAME}~Member\n", "Mail\nInvalid row\n"):
            put(site, panel, body)
            result = validate(runtime, ["--display-local-dir", str(site)])
            assert result.returncode == 2 and b"panels/mail.txt:2" in result.stderr, result.stderr
    checked = validate(runtime, ["--display-dir", str(defaults)])
    assert checked.returncode == 0, checked.stderr
    with tempfile.TemporaryDirectory(prefix="ln-display-activity-reading-") as folder:
        check_activity_and_reading(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-categories-reports-") as folder:
        check_numbered_categories_and_reports(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-mail-admin-stock-") as folder:
        check_mail_admin_and_stock(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-help-conference-") as folder:
        check_help_and_conference(runtime, Path(folder))

    for language, title in (("ja", "RTBBS 主メニュー"), ("en", "RTBBS-style menu")):
        initial = connect(
            runtime, ["--display-dir", str(defaults), "--menu", "--telnet", "--lang", language]
        )
        assert title.encode() in initial and b"LANG LIST" in initial, initial
        assert b"[ADMIN_MENU]" not in initial and b"DELETEUSER" not in initial, initial

    with tempfile.TemporaryDirectory(prefix="ln-admin-broadcast-") as folder:
        check_admin_broadcasts(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-call-vault-") as folder:
        check_call_and_vault_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-legacy-admin-") as folder:
        check_legacy_admin_reports(runtime, Path(folder))
    with tempfile.TemporaryDirectory() as folder:
        check_installed_help_and_selector(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-stock-settings-") as folder:
        check_stock_settings_and_role_guides(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-rtbbs-replies-") as folder:
        check_rtbbs_reply_resources(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-rtbbs-three-") as folder:
        check_rtbbs_three_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-charset-") as folder:
        check_submenu_charset(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-board-reader-") as folder:
        check_board_and_reader_overrides(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-special-lists-") as folder:
        check_special_lists(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-service-lists-") as folder:
        check_service_lists(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-rtbbs-audit-scan-") as folder:
        check_rtbbs_audit_and_scan(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-admin-") as folder:
        check_admin_display(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-themes-") as folder:
        check_themes_and_submenus(runtime, Path(folder))
    with tempfile.TemporaryDirectory() as folder:
        check_saved_theme(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-transfer-notices-") as folder:
        check_transfer_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-incoming-telegram-") as folder:
        check_incoming_telegram(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-display-connections-") as folder:
        check_connection_lists(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-display-menu-recovery-") as folder:
        check_menu_recovery(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-display-auth-") as folder:
        check_auth_resources(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-charset-dialog-") as folder:
        check_charset_resources(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-charset-transport-") as folder:
        check_charset_transport_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-runtime-notices-") as folder:
        check_runtime_guides(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-doors-") as folder:
        check_door_menus(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-standard-") as folder:
        root = Path(folder)
        for language in ("en", "ja"):
            for width in (40, 60, 80, 120):
                check_standard_menus(
                    runtime,
                    root / f"{language}-{width}",
                    language,
                    width,
                    submenus=width in (40, 80),
                )
            check_standard_menus(
                runtime, root / f"{language}-admin", language, 80, admin=True, submenus=True
            )
            check_standard_menus(
                runtime, root / f"{language}-disabled", language, 40, disabled=True
            )

    with tempfile.TemporaryDirectory(prefix="ln-display-") as folder:
        root = Path(folder)
        standard, local = root / "standard", root / "local"
        put(standard, "common/en/banner.txt", "common English\n")
        put(standard, "ui/rtbbs/ja/banner.txt", "standard UI Japanese\n")
        put(local, "common/ja/banner.txt", "local common Japanese\n")
        put(local, "ui/ktbbs/ja/banner.txt", "different UI\n")
        put(local, "ui/rtbbs/en/menus/main.txt", "English fallback menu\n")
        put(
            local,
            "ui/rtbbs/ja/menus/main.txt",
            "@FG:+CYAN@RTBBS ${BBS_NAME} ${CONNECTION_NO:03}@RESET@\n"
            "@IF IS_ADMIN@admin@ELSE@public@ENDIF@\n",
        )
        put(root, "legacy.txt", "legacy @IF DO_NOT_PARSE@ ${LITERAL}\n")
        options = ["--display-dir", str(standard), "--display-local-dir", str(local)]
        interactive = ["--menu", "--telnet", "--banner", str(root / "legacy.txt")]
        check_resource_precedence(runtime, root, local, options, interactive)

        check_member_news(runtime, root, local, options)

        switch = check_custom_ui_selection(runtime, root, local, options)

        check_locale_change(runtime, root, local, options, interactive, switch)

        check_saved_locale(runtime, root, options, switch)

        check_bad_translations(runtime, local, options)

        check_invalid_resource_fallbacks(runtime, standard, local, options, interactive)

        if os.name == "posix":
            check_unsafe_resource_files(runtime, root, local, options)


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
