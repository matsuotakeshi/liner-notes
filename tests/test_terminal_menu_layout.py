"""Capture real terminal menus with matching Telnet dimensions and synthetic data."""

import argparse
from contextlib import closing
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time
import unicodedata

from test_board import Server
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client

PROFILES = {
    "rtbbs": b"] > ",
    "mmm": b"MAIN>> ",
    "mash": b"MAIN>> ",
    "ktbbs": b"MAIN> ",
    "big-model": b"BIG> ",
    "wani-bbs": b"/> ",
    "net-cock": b"Menu> ",
    "vs": b"VS> ",
}
RESIZES = ((40, 24), (60, 24), (80, 24), (100, 30), (120, 40))
TITLES = {
    "mmm": ("Liner Notes / MMM", "Liner Notes / MMM"),
    "mash": ("MASH | Main", "MASH | 主メニュー"),
    "big-model": ("BIG-Model | Main", "BIG-Model | 主メニュー"),
    "wani-bbs": ("WANI-BBS | /", "WANI-BBS | /"),
    "net-cock": ("NET-COCK | Menu mode", "NET-COCK | メニュー方式"),
    "vs": ("VS | Main", "VS | 主メニュー"),
    "ktbbs": ("KTBBS | Main", "KTBBS | 主メニュー"),
    "ktbbs-read": ("KTBBS | Read", "KTBBS | 読書"),
    "ktbbs-files": ("KTBBS | Files", "KTBBS | ファイル"),
    "ktbbs-chat": ("KTBBS | Chat", "KTBBS | チャット"),
}
KTBBS_HEADINGS = {
    "ktbbs": ("Messages", "記事・メール"),
    "ktbbs-read": ("Browse", "読む・探す"),
    "ktbbs-files": ("Browse", "一覧・検索"),
    "ktbbs-chat": ("Members", "会員"),
}
MMM_PRIMARY = {"mmm", "mmm-mail", "mmm-notes", "mmm-filer", "mmm-settings", "mmm-editor"}
MMM_FRAMED = MMM_PRIMARY | {"mmm-extensions", "mmm-selector"}
SGR = re.compile(r"\x1b\[[0-9:;]*m")


def cell_count(text):
    return sum(
        2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
        for ch in SGR.sub("", text)
        if not unicodedata.combining(ch)
    )


def resize(client, width, height):
    client.send(b"\xff\xfa\x1f" + struct.pack(">HH", width, height) + b"\xff\xf0")


def run(binary, menu_dir, output=None, *, baseline=False):
    records = []
    for language, index in (("en", 0), ("ja", 1)):
        for width, height in RESIZES:
            with tempfile.TemporaryDirectory(prefix="ln-terminal-menu-") as scratch:
                root = Path(scratch)
                vault = root / "vault"
                subprocess.run(
                    [binary.with_name("vaultctl"), "init", vault], check=True, capture_output=True
                )
                options = ["--ui-policy", "MEMBERS", "--ui-allow", ",".join(PROFILES)]

                def start(**kwargs):
                    return Server(
                        str(binary),
                        root / "notes",
                        members=root / "members",
                        language=language,
                        menu_dir=menu_dir,
                        vault=vault,
                        options=options,
                        **kwargs,
                    )

                def record(name, payload, title=None):
                    screen = payload.decode("utf-8")
                    if title:
                        title_at = screen.find(title)
                        assert title_at >= 0, (name, screen)
                        start = screen.rfind("\n", 0, title_at) + 1
                        assert PASSWORD not in screen[:start]
                        screen = screen[start:]
                    screen = "\r\n".join(
                        line
                        for line in screen.split("\r\n")
                        if not any(
                            message in line
                            for message in ("UI preference saved.", "UIの希望設定を保存しました。")
                        )
                    )
                    assert PASSWORD not in screen
                    widths = [cell_count(line) for line in screen.splitlines()]
                    separators = []
                    if not baseline and (title or name == "rtbbs"):
                        assert max(widths) <= width, (name, width, screen)
                        if width == 80 and name != "rtbbs":
                            assert len(widths) <= height, (name, screen)
                    if not baseline and name in KTBBS_HEADINGS:
                        lines = screen.splitlines()
                        assert lines[0].strip() == title, (name, width, screen)
                        assert lines[1].startswith(KTBBS_HEADINGS[name][index]), screen
                        assert "\x1b" not in screen, (name, screen)
                        separators = [
                            [cell_count(line[:i]) + 1 for i, char in enumerate(line) if char == "|"]
                            for line in lines[2:]
                            if " | " in line
                        ]
                        if width >= 80:
                            assert separators and all(row == [26, 53] for row in separators), (
                                name,
                                screen,
                            )
                        if width == 40:
                            assert all(len(row) < 2 for row in separators), (name, screen)
                    if not baseline and name in MMM_FRAMED:
                        lines = screen.splitlines()
                        borders = [
                            i for i, line in enumerate(lines) if re.fullmatch(r"\+-+\+", line)
                        ]
                        assert len(borders) == 2 and "\x1b" not in screen, (name, screen)
                        frame = min(width - 1, 76)
                        top, bottom = borders
                        assert widths[top] == widths[bottom] == frame, (name, width, screen)
                        assert all(
                            line.startswith("| ")
                            and line.endswith(" |")
                            and cell_count(line) == frame
                            for line in lines[top + 1 : bottom]
                        ), (name, width, screen)
                        if name == "mmm" and width == 40:
                            commands = ("mail", "notes", "filer", "chat", "term", "games", "off")
                            for i, command in enumerate(commands, 1):
                                row = lines[top + i]
                                assert f"[{i}]" in row and f"({command})" in row, (row, screen)
                            assert not lines[top + 8].strip("| "), screen
                        if name == "mmm" and width >= 80:
                            cells = lines[top + 1 : top + 5]
                            assert all(
                                f"[{i}]" in cells[i - 1] and f"({cmd})" in cells[i - 1]
                                for i, cmd in enumerate(("mail", "notes", "filer", "chat"), 1)
                            )
                            assert all(
                                f"[{i}]" in cells[i - 5] and f"({cmd})" in cells[i - 5]
                                for i, cmd in enumerate(("term", "games", "off"), 5)
                            )
                        assert max(widths) <= width, (name, width, screen)
                        if width in (40, 80) and name in MMM_PRIMARY:
                            assert len(widths) <= height, (name, width, screen)
                    if output:
                        stem = f"{name}-{language}-{width}x{height}"
                        (output / f"{stem}.raw").write_bytes(screen.encode("utf-8"))
                        records.append(
                            {
                                "name": name,
                                "language": language,
                                "columns": width,
                                "rows": height,
                                "max_width": max(widths),
                                "lines": len(widths),
                                "section_dividers": separators,
                            }
                        )

                with closing(start()) as server, closing(Raw(server.port)) as raw:
                    auth(raw, "visitor", True)
                time.sleep(1.05)
                with (
                    closing(start(menu=True, telnet=True)) as server,
                    closing(Client(server.port)) as client,
                ):
                    first = PROFILES["rtbbs"]
                    client.until(first)
                    resize(client, width, height)
                    client.cmd("LOGIN visitor", b"> ")
                    client.cmd(PASSWORD, first)
                    record("rtbbs", client.cmd("MENU", first))
                    saved = (
                        "UI preference saved."
                        if language == "en"
                        else "UIの希望設定を保存しました。"
                    ).encode()
                    for profile, prompt in tuple(PROFILES.items())[1:]:
                        payload = client.cmd(f"UI {profile}", saved) + client.until(prompt)
                        titles = TITLES.get(profile)
                        record(
                            profile,
                            payload,
                            titles[index]
                            if titles and (not baseline or profile != "mmm")
                            else None,
                        )
                        if profile == "mmm":
                            for command, screen, sub_prompt in (
                                ("1", "mail", b"MAIL>> "),
                                ("2", "notes", b"NOTES>> "),
                                ("3", "filer", b"FILER>> "),
                                ("5", "settings", b"TERM>> "),
                            ):
                                record(f"mmm-{screen}", client.cmd(command, sub_prompt))
                                client.cmd(".", prompt)
                            client.cmd("post #1", b"Title> ")
                            client.cmd("Layout fixture", b"Text> ")
                            client.cmd("Menu capture without posting.", b"Text> ")
                            client.cmd(".", b"Editor>> ")
                            record("mmm-editor", client.cmd("?", b"Editor>> "))
                            client.cmd("q", b"NOTES>> ")
                            client.cmd("/", prompt)
                            record("mmm-extensions", client.cmd("LN", prompt))
                            record("mmm-selector", client.cmd("UI", prompt))
                            client.cmd("UI CANCEL", prompt)
                        if profile == "ktbbs":
                            client.cmd("R 1", b"READ> ")
                            record(
                                "ktbbs-read",
                                client.cmd("?", b"READ> "),
                                TITLES["ktbbs-read"][index],
                            )
                            client.cmd("0", prompt)
                            client.cmd(
                                "F", b"File board (" if language == "en" else "保管庫 (".encode()
                            )
                            client.until(b"> ")
                            client.cmd("", b"FILE> ")
                            record(
                                "ktbbs-files",
                                client.cmd("?", b"FILE> "),
                                TITLES["ktbbs-files"][index],
                            )
                            client.cmd("0", prompt)
                            client.cmd("C", b"CHAT> ")
                            record(
                                "ktbbs-chat",
                                client.cmd("?", b"CHAT> "),
                                TITLES["ktbbs-chat"][index],
                            )
                            client.cmd("//", prompt)
    if output:
        (output / "screens.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")
    print("PASS terminal menu capture: 8 profiles, 2 languages and 5 sizes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=lambda value: Path(value).resolve())
    parser.add_argument(
        "--menu-dir", type=lambda value: Path(value).resolve(), default=Path("menus").resolve()
    )
    parser.add_argument("--output", type=Path)
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
    run(args.binary, args.menu_dir, args.output, baseline=args.baseline)
