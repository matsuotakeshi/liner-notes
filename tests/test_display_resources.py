#!/usr/bin/env python3
"""Check the external display at the real RTBBS Telnet boundary."""
from contextlib import closing
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile

from test_board import Server
from test_members import auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize


def put(root, rel, data):
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(data, bytes):
        path.write_bytes(data)
    else:
        path.write_text(data, encoding="utf-8")


def validate(options):
    return subprocess.run(
        [runtime, "--check-display-resources", *options], capture_output=True,
        check=False, timeout=10,
    )


def read_until(sock, marker):
    data = b""
    while marker not in data:
        packet = sock.recv(4096)
        assert packet, data
        data += packet
    return data


def connect(args, interactive=True):
    with subprocess.Popen(
        [runtime, *args, "0"], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    ) as server:
        try:
            ready = server.stdout.readline().decode().strip().split()
            assert ready[:2] == ["LISTEN", "127.0.0.1"], (
                ready, server.stderr.read() if server.poll() is not None else b""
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


PROFILES = ("rtbbs", "mmm", "mash", "ktbbs", "big-model", "wani-bbs",
            "net-cock", "vs", "wwiv", "erika-k")
PROMPTS = (b"] > ", b"MAIN>> ", b"MAIN>> ", b"MAIN> ", b"BIG> ", b"/> ",
           b"Menu> ", b"VS> ", b"][General]: ", b"MAIN> ")


def check_standard_menus(root, language, width, admin=False, disabled=False):
    root.mkdir()
    admins = root / "admins" if admin else None
    password = "menu-test-only-8721"
    if admins:
        with closing(Server(runtime, root / "board", members=root / "members")) as server, \
                closing(Raw(server.port)) as client:
            auth(client, "menuuser", create=True, password=password)
        put(root, "admins", "1\n")
    flags = ["--disable", "mail", "--disable", "chat", "--disable", "vault"] if disabled else []
    options = ["--display-dir", str(defaults), "--ui-policy", "MEMBERS",
               "--ui-allow", ",".join(PROFILES), *flags]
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
    with closing(Server(runtime, root / "board", members=root / "members", admins=admins,
                        telnet=True, menu=True, language=language, options=options)) as server, \
            closing(Client(server.port)) as client:
        client.until()
        resize(client, width, 24)
        action = "LOGIN" if admin else "REGISTER"
        client.send(f"{action} menuuser\r\n{password}\r\n".encode())
        client.until()
        for name, prompt, heading in zip(PROFILES[1:], PROMPTS[1:], titles):
            response = client.cmd(f"UI {name}", saved) + client.until(prompt)
            screen = response.decode("utf-8")
            title = heading[index]
            assert title in screen, (name, screen)
            body = screen[screen.index(title):]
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
                    assert cell_count(row[:row.index(mail)]) == 54, body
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
                for item in (("Enter PDS", "PDSシステムへ移動"),
                             ("Incoming mail", "着信メール"), ("Call SYSOP", "SYSOP呼び出し")):
                    assert (item[index] in body) != disabled, body
            if name == "erika-k":
                for code in ("2  FM", "3  MAIL", "4  C"):
                    assert (code in body) != disabled, body
        assert password.encode() not in client.wire


runtime = str(Path(sys.argv[1]).resolve())
defaults = Path(__file__).resolve().parents[1] / "resources" / "default"
checked = validate(["--display-dir", str(defaults)])
assert checked.returncode == 0, checked.stderr
for language, title in (("ja", "RTBBS 主メニュー"), ("en", "RTBBS-style menu")):
    initial = connect(["--display-dir", str(defaults), "--menu", "--telnet", "--lang", language])
    assert title.encode() in initial and b"LANG LIST" in initial, initial
    assert b"[ADMIN_MENU]" not in initial and b"DELETEUSER" not in initial, initial

with tempfile.TemporaryDirectory(prefix="ln-display-standard-") as folder:
    root = Path(folder)
    for language in ("en", "ja"):
        for width in (40, 60, 80, 120):
            check_standard_menus(root / f"{language}-{width}", language, width)
        check_standard_menus(root / f"{language}-admin", language, 80, admin=True)
        check_standard_menus(root / f"{language}-disabled", language, 40, disabled=True)


with tempfile.TemporaryDirectory(prefix="ln-display-") as folder:
    root = Path(folder)
    standard, local = root / "standard", root / "local"
    put(standard, "common/en/banner.txt", "common English\n")
    put(standard, "ui/rtbbs/ja/banner.txt", "standard UI Japanese\n")
    put(local, "common/ja/banner.txt", "local common Japanese\n")
    put(local, "ui/ktbbs/ja/banner.txt", "different UI\n")
    put(local, "ui/rtbbs/en/menus/main.txt", "English fallback menu\n")
    put(local, "ui/rtbbs/ja/menus/main.txt",
        "@FG:+CYAN@RTBBS ${BBS_NAME} ${CONNECTION_NO:03}@RESET@\n"
        "@IF IS_ADMIN@admin@ELSE@public@ENDIF@\n")
    put(root, "legacy.txt", "legacy @IF DO_NOT_PARSE@ ${LITERAL}\n")
    options = ["--display-dir", str(standard), "--display-local-dir", str(local)]
    interactive = ["--menu", "--telnet", "--banner", str(root / "legacy.txt")]
    missing = validate(["--display-local-dir", str(root / "missing")])
    assert missing.returncode == 2 and b"directory is missing or unsafe" in missing.stderr, missing
    checked = validate(options)
    assert checked.returncode == 0, checked.stderr
    ja = connect([*options, *interactive])
    assert b"standard UI Japanese\r\n" in ja and b"local common Japanese" not in ja, ja
    assert b"RTBBS Liner Notes BBS 001\r\npublic\r\n" in ja, ja
    assert b"admin" not in ja and b"different UI" not in ja and b"\x1b" not in ja, ja
    color = connect([*options, *interactive, "--display-ansi"])
    assert b"\x1b[96mRTBBS Liner Notes BBS 001\x1b[0m" in color, color
    en = connect([*options, *interactive, "--lang", "en"])
    assert b"common English\r\n" in en and b"English fallback menu\r\n" in en, en
    raw = connect([*options, "--display-ansi"], interactive=False)
    assert raw == b"RTBBS-PROBE 1\r\nPONG\r\n", raw

    put(local, "ui/rtbbs/ja/banner.txt", "local UI Japanese\n")
    ja = connect([*options, *interactive])
    assert b"local UI Japanese\r\n" in ja and b"standard UI Japanese" not in ja, ja
    (local / "ui/rtbbs/ja/menus/main.txt").unlink()
    ja = connect([*options, *interactive])
    assert b"English fallback menu" in ja and b"different UI" not in ja, ja

    put(local, "ui/rtbbs/en/systemnews.txt",
        "@IF IS_MEMBER@Signed in as ${USER_NAME}@ELSE@Guest news@ENDIF@\n")
    server = Server(runtime, root / "board", members=root / "members",
                    telnet=True, menu=True, language="en", options=options)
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

    profiles, prompts = PROFILES, PROMPTS
    for name in profiles:
        put(local, f"ui/{name}/en/menus/main.txt",
            f"Custom menu [{name}] @IF HAS_MAIL@mail-enabled@ELSE@mail-disabled@ENDIF@\n")
    switch = ["--ui-policy", "MEMBERS", "--ui-allow", ",".join(profiles)]
    server = Server(runtime, root / "board", members=root / "members", telnet=True,
                    menu=True, language="en", options=[*options, *switch, "--disable", "mail"])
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
            assert b"erika-k" in chooser, chooser
            client.cmd("UI CANCEL", prompt)
    finally:
        client.close()
        server.close()

    put(local, "languages.txt", "de-AT\n")
    put(local, "common/de/banner.txt", "Parent language banner\n")
    put(local, "common/de/messages.txt",
        "LANGUAGE_CHANGED=Selected ${LANGUAGE}\nLANGUAGE_ERROR=Unavailable language\n")
    put(local, "ui/rtbbs/de-AT/menus/main.txt", "Austrian main ${LANGUAGE}\n")
    put(local, "ui/rtbbs/de-AT/menus/settings.txt", "Austrian settings\n")
    put(local, "ui/rtbbs/de/help/index.txt", "Parent help\n")
    put(local, "ui/mmm/de/menus/main.txt", "MMM parent locale ${LANGUAGE}\n")
    put(local, "ui/mmm/de/menus/settings.txt", "MMM settings parent locale\n")
    at = connect([*options, *interactive, "--lang", "DE-at"])
    assert b"Parent language banner\r\n" in at and b"Austrian main de-AT\r\n" in at, at
    invalid = subprocess.run([runtime, *options, "--lang", "../de", "0"],
                             capture_output=True, timeout=5)
    assert invalid.returncode == 2 and b"invalid --lang" in invalid.stderr, invalid

    server = Server(runtime, root / "locale-board", members=root / "locale-members",
                    telnet=True, menu=True, language="en", options=[*options, *switch])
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

    server = Server(runtime, root / "locale-board", members=root / "locale-members",
                    telnet=True, menu=True, language="en", options=[*options, *switch])
    client = Client(server.port)
    try:
        client.until()
        client.cmd("LOGIN localeuser", b"> ")
        client.cmd("example-locale-test-1933", b"MAIN>> ")
        assert b"MMM parent locale de-AT\r\n" in client.cmd("?", b"MAIN>> ")
    finally:
        client.close()
        server.close()

    put(local, "languages.txt", "de-AT\nde-at\n")
    rejected = validate(options)
    assert rejected.returncode == 2 and b"languages.txt:2: duplicate" in rejected.stderr, rejected
    put(local, "languages.txt", "de-AT\n")
    put(local, "common/de/messages.txt", "LANGUAGE_CHANGED=value\nLANGUAGE_CHANGED=duplicate\n")
    rejected = validate(options)
    assert rejected.returncode == 2 and b"messages.txt:2: duplicate" in rejected.stderr, rejected
    put(local, "common/de/messages.txt", "LANGUAGE_CHANGED=Selected ${LANGUAGE}\n")

    put(local, "common/en/banner.txt", b"line\n\x1b]52;test\a")
    rejected = validate(options)
    assert rejected.returncode == 2 and b"banner.txt:2:" in rejected.stderr, rejected
    fallback = connect([*options, *interactive])
    assert b"legacy @IF DO_NOT_PARSE@ ${LITERAL}\r\n" in fallback, fallback
    assert b"local UI Japanese" not in fallback and b"English fallback menu" not in fallback, fallback
    optional = connect([*options, *interactive, "--lang", "de-AT"])
    assert b"legacy @IF DO_NOT_PARSE@" in optional and b"Austrian main" not in optional, optional

    if os.name == "posix":
        (local / "common/en/banner.txt").unlink()
        (local / "common/en/banner.txt").symlink_to(root / "legacy.txt")
        rejected = validate(options)
        assert rejected.returncode == 2 and b"unsafe file" in rejected.stderr, rejected
        (local / "common/en/banner.txt").unlink()
        os.mkfifo(local / "common/en/banner.txt")
        rejected = validate(options)
        assert rejected.returncode == 2 and b"unsafe file" in rejected.stderr, rejected
