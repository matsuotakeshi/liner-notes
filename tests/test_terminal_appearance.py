"""Verify terminal appearance without using a separate runtime per UI or palette."""

from contextlib import closing
from pathlib import Path
import sys
import tempfile

from test_board import Server
from test_members import PASSWORD
from test_telnet import Client
from test_terminal_menu_layout import PROFILES, TITLES, SGR, cell_count, resize


PROMPTS = {**PROFILES, "wwiv": b"][General]: ", "erika-k": b"MAIN> "}


HEADINGS = {
    **TITLES,
    "rtbbs": ("Liner notes — RTBBS-style menu", "Liner notes — RTBBS 主メニュー"),
    "wwiv": ("WWIV / Liner Notes  [BBS]",) * 2,
    "erika-k": ("Liner Notes | ERIKA-K style", "Liner Notes | 絵理香K版風"),
}


def register(client, user, width):
    client.until()
    resize(client, width, 24)
    client.send(f"REGISTER {user}\r\n{PASSWORD}\r\n".encode())
    client.until()


def select_theme(client, command, reference):
    if reference:
        client.cmd("UI rtbbs")
    # UI selection and preference persistence may each emit a prompt.
    # Synchronize on the actual response before consuming its prompt.
    status = {"ansi off": b"ANSI OFF", "ANSI RESET": b"ANSI DEFAULT"}.get(command)
    if status:
        client.cmd("THEME " + command, status)
        client.until()
    else:
        client.cmd("THEME " + command)


def read_menu_screen(client, ui, prompt, index, saved):
    if ui == "rtbbs":
        screen = (
            client.cmd("MENU", HEADINGS[ui][index].encode()) + client.until()
        ).decode()
    else:
        screen = (client.cmd("UI " + ui, saved) + client.until(prompt)).decode()
        if ui == "wwiv":
            # WWIV may suppress the automatic menu on re-entry.
            screen = (
                client.cmd("?", HEADINGS[ui][index].encode()) + client.until(prompt)
            ).decode()
    return screen


def check_menu_style(screen, title, case, color, width):
    if color:
        assert f"\x1b[{color}m{title}\x1b[0m" in screen, (case, screen)
    else:
        assert "\x1b" not in screen, (case, screen)
    plain = SGR.sub("", screen)
    assert title in plain, (case, plain)
    menu = plain[plain.rfind("\n", 0, plain.index(title)) + 1 :]
    assert all(cell_count(line) <= width for line in menu.splitlines()), (case, menu)
    return menu


def matrix(binary, root, language, width):
    defaults = Path(__file__).resolve().parents[1] / "resources/default"
    options = [
        "--display-dir",
        str(defaults),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        ",".join(PROMPTS),
    ]
    index = int(language == "ja")
    saved = ("UI preference saved.", "UIの希望設定を保存しました。")[index].encode()
    reference = {}
    with (
        closing(
            Server(
                binary,
                root / "board",
                members=root / "members",
                menu=True,
                telnet=True,
                language=language,
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        register(client, "menuuser", width)
        for command, color in (
            ("default", 36),
            ("contrast", 97),
            ("ansi off", None),
            ("ANSI RESET", 97),
            ("monochrome", None),
        ):
            select_theme(client, command, reference)
            for ui, prompt in PROMPTS.items():
                screen = read_menu_screen(client, ui, prompt, index, saved)
                title = HEADINGS[ui][index]
                case = (ui, command, language, width)
                menu = check_menu_style(screen, title, case, color, width)
                assert reference.setdefault(ui, menu) == menu, (case, menu, reference[ui])
                if ui == "net-cock" and command == "ansi off":
                    assert "\x1b" not in client.cmd("CLS", prompt).decode()
            assert len(reference) == 10
    print(f"PASS terminal appearance {language} {width} columns, {len(reference)} UIs x 5 modes")


def stock(binary, root):
    # Automatic resource discovery must obey the switch, independently per client.
    with (
        closing(
            Server(
                binary,
                root / "board",
                members=root / "members",
                menu=True,
                telnet=True,
                language="en",
                options=["--display-ansi", "--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mash"],
            )
        ) as server,
        closing(Client(server.port)) as first,
        closing(Client(server.port)) as other,
    ):
        register(first, "readerone", 80)
        register(other, "readertwo", 80)
        assert b"ANSI OFF" in first.cmd("THEME ANSI OFF")
        assert b"ANSI OFF" in first.cmd("THEME ANSI")
        # MASH uses the shipped template in stock mode. RTBBS also supports legacy menus.
        plain = first.cmd("UI mash", b"MAIN>> ")
        assert b"MASH | Main" in plain and b"\x1b" not in plain, plain
        colored = other.cmd("UI mash", b"MAIN>> ")
        assert b"\x1b[36mMASH | Main" in colored, colored
        first.cmd("THEME ANSI RESET", b"MAIN>> ")
        first.cmd("UI rtbbs")
        assert b"\x1b[36mMASH | Main" in first.cmd("UI mash", b"MAIN>> ")


if __name__ == "__main__":
    runtime = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory() as tmp:
        stock(runtime, Path(tmp))
    for lang in ("en", "ja"):
        for columns in (40, 60, 80, 120):
            with tempfile.TemporaryDirectory() as tmp:
                matrix(runtime, Path(tmp), lang, columns)
