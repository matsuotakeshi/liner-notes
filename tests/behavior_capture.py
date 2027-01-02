"""One test driver for two independently built runtimes. Temporary synthetic data only."""

from contextlib import closing
import json
import os
from pathlib import Path
import shutil
import sys

from test_automatic_registration import UI, profiles, verify_approvals
from test_board import Server, post, read
from test_catalog import CONFIG, boards
from test_board_reachability import LOGIN
from test_mail import read as mail_read, send
from test_members import PASSWORD, auth, mark, unread
from test_runtime import Client as Raw
from test_stage58 import cmd
from test_telnet import Client
from terminal_screen_fixture import resize

PROFILES = tuple(UI)
PROMPTS = tuple(LOGIN[name][1] for name in PROFILES)
BINARY = str(Path("runtime").resolve())
DISPLAY = Path("resources/default").resolve()
STORES = {"flat": None, "sqlite": "--database", "structured": "--database-structured"}
LANGUAGES = ("ja", "en")
WIDTHS = (40, 80, 120)


def station_options():
    # Both runtimes set their own TZ before greeting the member.
    return ["--timezone", os.environ.get("LINER_BEHAVIOR_ZONE", "UTC")]


def station(root, mode):
    flag = STORES[mode]
    options = [flag, str(root / "store.sqlite")] if flag else []
    return Server(
        BINARY,
        root / "notes",
        members=root / "members",
        catalog=root / "catalog" if (root / 'catalog').exists() else None,
        bind="127.0.0.1",
        options=station_options() + options,
    )


def seed(folder):
    """Create the original data once using only the reference runtime."""
    for mode in STORES:
        root = folder / mode
        root.mkdir(parents=True)
        with closing(station(root, mode)) as server, closing(Raw(server.port)) as alice:
            auth(alice, "alice", create=True)
            with closing(Raw(server.port)) as bob:
                auth(bob, "bob", create=True)
            assert post(alice, "Base", "First\n.本文") == 1
            assert send(alice, "bob", "Private", "配達確認") == 1
        assert server.proc.returncode == 0
        (root / "catalog").write_text(CONFIG, encoding="utf-8")
    for language in LANGUAGES:
        root = folder / language
        root.mkdir()
        (root / "catalog").write_text("1|0|all|member|General\n", encoding="utf-8")
        with (
            closing(
                Server(
                    BINARY,
                    root / "notes",
                    members=root / "members",
                    language=language,
                    options=station_options(),
                    bind="127.0.0.1",
                )
            ) as server,
            closing(Raw(server.port)) as alice,
        ):
            auth(alice, "alice", create=True)
        assert server.proc.returncode == 0


def storage(root, mode):
    """Check expected semantics as well as comparing the two observations."""
    with closing(station(root, mode)) as server, closing(Raw(server.port)) as client:
        auth(client, "bob")
        visible = [int(row.split()[0][1:]) for row in boards(client)]
        assert visible == [1, 2, 5, 6, 7]
        denied = [cmd(client, f"BOARD {n}") for n in (3, 4)]
        assert denied == [b"ERR board unavailable"] * 2
        assert read(client, 1) == (0, "Base", "First\r\n.本文\r\n")
        assert unread(client) == [1]
        assert "配達確認".encode() in mail_read(client, 1)
        assert cmd(client, "0") == b"MAIL CLOSED"
        assert post(client, "Reply", "Reply text", 1) == 2
        assert post(client, "Nested", "Nested text", 2) == 3
        mark(client, 2)
    assert server.proc.returncode == 0
    with closing(station(root, mode)) as server, closing(Raw(server.port)) as client:
        auth(client, "bob")
        thread = [read(client, n) for n in (1, 2, 3)]
        assert [item[0] for item in thread] == [0, 1, 2]
        remaining = unread(client, 1)
        assert remaining == [1, 3]
        with closing(Raw(server.port)) as author:
            auth(author, "alice")
            assert b"READ 1" in mail_read(author, 1)
            assert cmd(author, "0") == b"MAIL CLOSED"
            assert unread(author, 1) == [1, 2, 3]
    assert server.proc.returncode == 0
    return dict(
        visible=visible,
        refused=[s.decode() for s in denied],
        thread=thread,
        unread=remaining,
        mail_read=True,
        stop=server.proc.returncode,
    )


def capture_session(client, language, width, output):
    saved = (
        "UI preference saved." if language == "en" else "UIの希望設定を保存しました。"
    ).encode()
    client.until(PROMPTS[0])
    resize(client, width, 24)
    client.cmd("LOGIN alice", b"> ")
    client.cmd(PASSWORD, PROMPTS[0])
    for i, (name, prompt) in enumerate(zip(PROFILES, PROMPTS, strict=True)):
        print("Telnet", name, language, width, flush=True)
        if i == 0:
            menu = client.cmd("MENU", prompt)
        else:
            menu = client.cmd("UI " + name, saved) + client.until(prompt)
        choices = client.cmd("UI", prompt)
        assert b"erika-k" in choices
        back = client.cmd("UI CANCEL", prompt)
        for step, data in (("menu", menu), ("selector", choices), ("return", back)):
            assert data.endswith(prompt) and PASSWORD.encode() not in data
            data.decode("utf-8", errors="strict")
            (output / f"{name}-{language}-{width}-{step}.bin").write_bytes(data)


def terminals(folder, work, language, output):
    root = work / language
    root.mkdir()
    site = station_options()
    profiles(BINARY, root, language, output, DISPLAY, site_options=site)
    verify_approvals(BINARY, root, language, DISPLAY, site_options=site)
    options = [
        *site,
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        ",".join(PROFILES),
        "--display-dir",
        str(DISPLAY),
    ]
    for width in WIDTHS:
        base = work / f"{language}-{width}"
        shutil.copytree(folder / language, base)
        with closing(
            Server(
                BINARY,
                base / "notes",
                members=base / "members",
                catalog=base / "catalog",
                bind="127.0.0.1",
                telnet=True,
                menu=True,
                language=language,
                options=options,
            )
        ) as server:
            with closing(Client(server.port)) as client:
                capture_session(client, language, width, output)
        assert server.proc.returncode == 0


def capture(folder, work, output):
    assert len(PROFILES) == 10 and set(LOGIN) == set(UI)
    work.mkdir()
    output.mkdir()
    for mode in STORES:
        base = work / mode
        shutil.copytree(folder / mode, base)
        result = storage(base, mode)
        (output / f"{mode}.json").write_bytes(json.dumps(result, sort_keys=True).encode())
    for lang in LANGUAGES:
        terminals(folder, work, lang, output)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions required")
    if sys.argv[1] == "seed":
        seed(Path(sys.argv[2]))
    elif sys.argv[1] == "capture":
        capture(*map(Path, sys.argv[2:]))
    else:
        raise ValueError("Expected seed or capture")
