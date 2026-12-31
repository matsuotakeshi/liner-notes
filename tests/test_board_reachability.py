"""Ten real Telnet board selectors over a common, isolated SQLite catalog."""

import asyncio
from contextlib import closing
from pathlib import Path
import re
import sys
import tempfile

from test_board import Server, post
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client, naws_frame

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from webui.bridge import Bridge


FLAT = ("rtbbs", "ktbbs", "wwiv")
TREES = {
    "mmm": ("notes", b"NOTES>> ", b"NOTES>> ", "3", ".", b"Sub-boards"),
    "mash": ("map", b"NOTES>> ", b"NOTES>> ", "3", ".", b"Sub-boards"),
    "big-model": ("B", b"SIG> ", b"BOARD> ", "B", "0", b"Child boards"),
    "wani-bbs": ("b", b"/board> ", None, "b", "cd ..", b"Child boards"),
    "net-cock": ("BREAD", b"Board> ", b"Read> ", "GROUP", "0", b"Child boards"),
    "vs": ("B", b"Tree> ", b"Message> ", "*", ".", b"Child boards"),
}
HIERARCHICAL = (*TREES, "erika-k")
LOGIN = {
    "rtbbs": (b"] > ", b"] > ", b"> "),
    "ktbbs": (b"User ID > ", b"MAIN> ", b"Password> "),
    "mmm": (b"LOGIN>> ", b"MAIN>> ", b"Password> "),
    "mash": (b"LOGIN>> ", b"MAIN>> ", b"Password> "),
    "big-model": (b"ID > ", b"BIG> ", b"Password> "),
    "wani-bbs": (b"Login> ", b"/> ", b"Password> "),
    "net-cock": (b"ID> ", b"Menu> ", b"Password> "),
    "vs": (b"VS ID> ", b"VS> ", b"Password> "),
    "wwiv": (b"WWIV Login: ", b"[1][General]: ", b"Password> "),
    "erika-k": (b"ID> ", b"MAIN> ", b"Password> "),
}
VISIBLE = [1, 2, 5, 9, 11, 4, 6, 7, 12, 14, 15, 16]
PRIVATE = (b"Restricted child", b"Hidden parent", b"Restricted grandchild", b"Delegated child")


def raw_command(client, command, expected):
    client.send(command.encode() + b"\r\n")
    client.expect(expected)


def login(client, profile, user="reader"):
    initial, menu, secret = LOGIN[profile]
    client.until(initial)
    client.cmd(user if profile == "ktbbs" else "LOGIN " + user, secret)
    client.cmd(PASSWORD, menu)


def row_number(output, board):
    match = re.search(rb"(?m)^\[?([1-8])(?:\]|/[A-O])? +#" + str(board).encode() + rb" ", output)
    assert match, (board, output)
    return match[1].decode()


def row_ids(output, rtbbs=False):
    pattern = rb"(?m)^([0-9]+)  .*Unread:" if rtbbs else rb"(?m)^\[?[1-8](?:\]|/[A-O])? +#([0-9]+) "
    return [int(n) for n in re.findall(pattern, output)]


def open_board(client, profile, prompt, rows, board):
    if profile == "wani-bbs":
        prompt = f"/board/{board}> ".encode()
    return client.cmd(row_number(rows, board), prompt)


def tree(client, profile):
    command, chooser, prompt, children, up, hint = TREES[profile]
    root = client.cmd(command, chooser)
    assert row_ids(root) == [1, 6, 12, 14, 15, 16], root
    assert b"General [+]" in root and b"Other [+]" in root and b"Empty [+]" not in root, root
    parent = open_board(client, profile, prompt, root, 1)
    assert hint in parent, parent
    child = client.cmd(children, chooser)
    assert row_ids(child) == [2, 5, 4], child
    assert b"Shared board" in child and b"Common [+]" in child, child
    assert b"Public parent [+]" not in child, child
    open_board(client, profile, prompt, child, 5)
    grandchild = client.cmd(children, chooser)
    assert row_ids(grandchild) == [9] and b"Deep [+]" in grandchild, grandchild
    open_board(client, profile, prompt, grandchild, 9)
    deep = client.cmd(children, chooser)
    assert row_ids(deep) == [11] and b"Leaf [+]" not in deep, deep
    assert row_ids(client.cmd(up, chooser)) == [9]
    open_board(client, profile, prompt, grandchild, 9)
    deep = client.cmd(children, chooser)
    leaf = open_board(client, profile, prompt, deep, 11)
    assert hint not in leaf, leaf
    assert not row_ids(client.cmd(children, chooser))
    for _ in range(3):
        siblings = client.cmd(up, chooser)
    assert row_ids(siblings) == [2, 5, 4], siblings
    shared = open_board(client, profile, prompt, siblings, 2)
    assert b"Shared board" in shared, shared
    for page in (root, child, grandchild, deep):
        assert all(name not in page for name in PRIVATE), page


def erika_tree(client, message):
    def numbered(page):
        return [int(n) for n in re.findall(rb"(?m)^\[[1-8]\].* \(#([0-9]+)\)", page)]

    root = client.cmd("BM", b"BOARD> ")
    assert numbered(root) == [1, 6, 12, 14, 15, 16], root
    assert b"+ General" in root and all(name not in root for name in PRIVATE), root
    client.cmd("1", b"BOARD> ")
    children = client.cmd("SUB", b"(BJ\\1) BOARD> ")
    assert numbered(children) == [2, 5, 4] and b"Shared board" in children, children
    client.cmd("2", b"BOARD> ")
    grandchildren = client.cmd("SUB", b"(BJ\\5) BOARD> ")
    assert numbered(grandchildren) == [9] and b"Deep" in grandchildren, grandchildren
    client.cmd("1", b"BOARD> ")
    great_grandchildren = client.cmd("SUB", b"(BJ\\9) BOARD> ")
    assert numbered(great_grandchildren) == [11], great_grandchildren
    assert numbered(client.cmd("", b"(BJ\\5) BOARD> ")) == [9]
    siblings = client.cmd("", b"(BJ\\1) BOARD> ")
    assert numbered(siblings) == [2, 5, 4]
    assert b"Shared board" in client.cmd("1", b"BOARD> ")
    assert b"Shared fixture" in client.cmd("BX", b"INDEX> ")
    body = client.cmd(f"BR {message}", b"APPEND> ")
    assert b"Shared body" in body and b"Reply body" in body, body
    for page in (root, children, grandchildren, great_grandchildren):
        assert all(name not in page for name in PRIVATE), page


def _check_flat_names(first, second):
    assert all(name not in first + second for name in PRIVATE)
    assert (first + second).count(b"Common") == 2


def _rtbbs_pages(client, chooser):
    first = client.cmd("B", chooser)
    second = client.cmd("+", chooser)
    assert row_ids(first, True) + row_ids(second, True) == VISIBLE, (first, second)
    _check_flat_names(first, second)
    selected = client.cmd("BOARD 2", chooser)
    assert b"Shared board" in selected and b"Shared fixture" in selected, selected
    client.cmd("B", chooser)


def _ktbbs_pages(client, chooser):
    def flat_ids(output):
        return [int(n) for n in re.findall(rb"(?m)^#([0-9]+)  ", output)]

    client.cmd("R", chooser)
    first = client.cmd("?", chooser)
    second = client.cmd("L", chooser)
    assert flat_ids(first) + flat_ids(second) == VISIBLE, (first, second)
    _check_flat_names(first, second)
    assert b"#2  Shared board" in client.cmd("?", chooser)


def _check_moved_ktbbs_board(client, chooser, admin):
    client.cmd("?", chooser)
    admin.cmd("BOARDSET 2|6|all|member|Shared board|", b"BOARD UPDATED 2\r\n")
    try:
        assert b"Shared board" in client.cmd("#2", b"READ> ")
        assert b"Shared fixture" in client.cmd("L 1", b"LIST> ")
    finally:
        admin.cmd("BOARDSET 2|1|all|member|Shared board|", b"BOARD UPDATED 2\r\n")


def flat(client, profile, admin):
    is_rtbbs = profile == "rtbbs"
    if is_rtbbs:
        chooser = LOGIN["rtbbs"][1]
        _rtbbs_pages(client, chooser)
    else:
        chooser = b"Board (? list / 0 back) > "
        _ktbbs_pages(client, chooser)

    # Each displayed ID is stable and the worker rechecks its latest ACL.
    admin.cmd("BOARDSET 2|1|g1|g1|Shared board|", b"BOARD UPDATED 2\r\n")
    command = "BOARD 2" if is_rtbbs else "2"
    denied = client.cmd(command, chooser)
    assert b"unavailable" in denied.lower() and b"Shared fixture" not in denied, denied
    admin.cmd("BOARDSET 2|1|all|member|Shared board|", b"BOARD UPDATED 2\r\n")
    if not is_rtbbs:
        _check_moved_ktbbs_board(client, chooser, admin)


async def web_connector(server, message):
    bridge = await Bridge("127.0.0.1", server.port).open()
    try:
        await bridge.command("LOGIN reader")
        login_result = await bridge.command(PASSWORD)
        assert login_result["state"]["user"] == 2, login_result

        boards = []
        cursor = 1
        for _ in range(2):
            data = (await bridge.view("boards", 1, cursor))["data"]
            boards.extend(data["boards"])
            cursor = data["next"]
        assert not cursor and [int(board["id"]) for board in boards] == VISIBLE, boards
        shared = next(board for board in boards if int(board["id"]) == 2)
        assert int(shared["parent"]) == 1 and shared["title"] == "Shared board", shared
        assert "ERR board unavailable" in (await bridge.command("BOARD 3"))["text"]
        await bridge.command("BOARD 2")
        article = (await bridge.view("read", message, 1))["data"]["article"]
        assert article["title"] == "Shared fixture", article
    finally:
        await bridge.close()


def _write_catalog(catalog):
    catalog.write_text(
        "1|0|all|member|General\n2|1|all|member|Shared board\n3|1|g1|g1|Restricted child\n"
        "4|1|all|member|Public parent\n5|1|all|member|Common\n6|0|all|member|Other\n"
        "7|6|all|member|Common\n8|0|g1|g1|Hidden parent\n9|5|all|member|Deep\n"
        "10|4|g1|g1|Restricted grandchild\n11|9|all|member|Leaf\n12|0|all|member|Empty\n"
        "13|8|all|member|Delegated child\n14|0|all|member|Page one\n15|0|all|member|Page two\n"
        "16|0|all|member|Page three\n",
        encoding="utf-8",
    )


def _seed_shared_thread(server):
    with closing(Raw(server.port)) as client:
        auth(client, "admin")
        raw_command(client, "SIGOP 13 4", b"SIGOP SET 13 4")
        raw_command(client, "BOARDSET 4|1|all|member|Public parent|", b"BOARD UPDATED 4")
        raw_command(client, "BOARDOPTIONS 4 BOARD 99 0 0 1000", b"BOARD OPTIONS SAVED")
        raw_command(client, "BOARD 2", b"BOARD 2 Shared board")
        message = post(client, "Shared fixture", "Shared body")
        post(client, "Shared reply", "Reply body", message)
    return message


def _check_wwiv_pages(client, message):
    main = LOGIN["wwiv"][1]
    first = client.cmd("*", main)
    second = client.cmd("MORE", main)
    assert [int(n) for n in re.findall(rb"(?m)^ *(\d+) : ", first + second)] == VISIBLE
    _check_flat_names(first, second)
    client.cmd("2", b"[2][Shared board]: ")
    assert b"Shared fixture" in client.cmd("ST", b"Read: ")
    assert b"Shared body" in client.cmd(str(message), b"Read: ")


def _check_delegated_switch(start):
    with closing(start("mmm")) as server, closing(Client(server.port)) as client:
        login(client, "mmm", "delegate")
        boards = client.cmd("notes", b"NOTES>> ")
        assert b"Delegated child" in boards and b"Hidden parent" not in boards, boards
        assert b"Delegated child" in client.cmd(row_number(boards, 13), b"NOTES>> ")
        client.cmd("/", b"MAIN>> ")
        client.cmd("UI ktbbs", b"UI preference saved.")
        client.until(b"MAIN> ")
        assert b"Delegated child" in client.cmd("R #13", b"READ> ")


def _check_narrow_mash(start):
    with closing(start("mash", "ja")) as server, closing(Client(server.port)) as client:
        login(client, "mash", "japanese")
        client.send(naws_frame(40, 24))
        assert b"General [+]" in client.cmd("map", b"NOTES>> ")
        parent = client.cmd("1", b"NOTES>> ")
        assert "子ボード".encode() in parent, parent


def run(binary, display=False):
    with tempfile.TemporaryDirectory(prefix="ln-board-reach-") as tmp:
        root = Path(tmp)
        notes, members, catalog, admins, accounts = (
            root / name for name in ("notes", "members", "catalog", "admins", "link-accounts")
        )
        _write_catalog(catalog)
        db = ["--database-structured", str(root / "state.sqlite")]
        with closing(Server(binary, notes, members=members, catalog=catalog, options=db)) as server:
            for user in ("admin", "reader", "link", "delegate", "japanese"):
                with closing(Raw(server.port)) as client:
                    auth(client, user, True)
        admins.write_text("1\n", encoding="ascii")
        accounts.write_text("3 2\n", encoding="ascii")
        options = db + [
            "--link-accounts",
            str(accounts),
            "--ui-policy",
            "MEMBERS",
            "--ui-allow",
            ",".join((*FLAT, *HIERARCHICAL)),
        ]

        def start(profile, language="en"):
            resources = Path(__file__).resolve().parents[1] / "resources" / "default"
            presentation = ["--display-dir", str(resources)] if display else []
            return Server(
                binary,
                notes,
                members=members,
                catalog=catalog,
                admins=admins,
                telnet=True,
                menu=True,
                language=language,
                options=options + ["--ui-default", profile] + presentation,
            )

        def raw_login(server, profile, user):
            client = Client(server.port)
            client.until(LOGIN[profile][0])
            client.cmd("RAW", b"RAW\r\n")
            client.cmd("LOGIN " + user, b"PASSWORD\r\n")
            client.cmd(PASSWORD, f"LOGGED IN {user}\r\n".encode())
            return client

        # Populate in RAW so the exact same articles and replies are seen by
        # the flat and hierarchical selectors, including across restarts.
        with closing(
            Server(binary, notes, members=members, catalog=catalog, admins=admins, options=options)
        ) as server:
            message = _seed_shared_thread(server)
        for profile in (*FLAT, *HIERARCHICAL):
            with closing(start(profile)) as server, closing(Client(server.port)) as client:
                login(client, profile)
                if profile == "wwiv":
                    _check_wwiv_pages(client, message)
                elif profile == "erika-k":
                    erika_tree(client, message)
                elif profile in TREES:
                    tree(client, profile)
                else:
                    with closing(raw_login(server, profile, "admin")) as admin:
                        if profile == "rtbbs":
                            legacy = admin.cmd("BOARDS", b"END NEXT ")
                            assert b"  #2 parent=1 depth=1 " in legacy, legacy
                            admin.until(b"\r\n")
                        flat(client, profile, admin)
                print(f"PASS: {profile} board selector", flush=True)
        _check_delegated_switch(start)
        _check_narrow_mash(start)
        with closing(start("rtbbs")) as server:
            asyncio.run(web_connector(server, message))
        print(
            "PASS: ten Telnet selectors, RAW/Web connectors, delegated discovery and UI switching"
        )


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()), display="--display-resources" in sys.argv[2:])
