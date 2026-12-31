"""Shared command-line options and screen index for Telnet menu captures."""

import argparse
from contextlib import closing
import json
from pathlib import Path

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


def register_menu_users(binary, notes, members, catalog, data, admins):
    with closing(
        Server(str(binary), notes, members=members, catalog=catalog, options=data)
    ) as seed:
        for user in ("alice", "bob", "observer"):
            with closing(Raw(seed.port)) as raw:
                auth(raw, user, True)
    admins.write_text("1\n", encoding="ascii")
