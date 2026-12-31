"""Shared station setup, command-line options and screen index for Telnet menu captures."""

import argparse
from contextlib import closing
import json
from pathlib import Path
import time

from terminal_screen_fixture import cell_count
from test_board import Server
from test_members import auth
from test_runtime import Client as Raw


def capture_arguments(description, *, allow_menu_dir=False):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("binary", type=lambda name: Path(name).resolve())
    if allow_menu_dir:
        parser.add_argument(
            "--menu-dir", type=lambda name: Path(name).resolve(), default=Path("menus").resolve()
        )
    parser.add_argument("--output", type=Path)
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
    return args


def save_menu_frame(path, frame, *, password, width, check_width, context):
    """Reject exposed passwords even when recording baseline or unbounded screens."""
    screen = frame.decode("utf-8")
    assert password not in screen
    if check_width:
        assert max(map(cell_count, screen.splitlines())) <= width, (*context, screen)
    path.write_bytes(frame)


def write_screen_index(output, records):
    if output:
        (output / "screens.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")


def _register_users(server, names, admins):
    with closing(server) as seed:
        for name in names:
            with closing(Raw(seed.port)) as raw:
                auth(raw, name, True)
    admins.write_text("1\n", encoding="ascii")


def register_menu_users(binary, notes, members, catalog, data, admins):
    server = Server(str(binary), notes, members=members, catalog=catalog, options=data)
    _register_users(server, ("alice", "bob", "observer"), admins)


def register_menu_roles(server, admins):
    _register_users(server(interactive=False), ("moderator", "writer"), admins)
    time.sleep(1.05)


def start_role_server(binary, root, catalog, admins, vault, *, language, interactive, options):
    """Recheck the admin list after registering the moderator and writer over RAW."""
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
        options=options,
    )
