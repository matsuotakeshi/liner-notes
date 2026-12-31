"""Shared station setup, command-line options and screen index for Telnet menu captures."""

import argparse
from contextlib import closing
import json
from pathlib import Path
import tempfile
import time

from terminal_screen_fixture import cell_count
from member_fixture import register_raw_members
from test_board import Server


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


def run_raw_capture(capture, *, prefix=None):
    """Keep the optional positional output directory used by the raw Telnet captures."""
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    if args.output is not None:
        capture(args.binary.resolve(), args.output, args.baseline)
    else:
        with tempfile.TemporaryDirectory(prefix=prefix) as directory:
            capture(args.binary.resolve(), Path(directory), args.baseline)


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
        register_raw_members(seed, names)
    admins.write_text("1\n", encoding="ascii")


# Registration order determines the first ID in the admin list.
_OBSERVED_ROLES = (("admin", "alice"), ("member", "bob"))


def observed_menu_cases():
    for width in (40, 60, 80, 120):
        for role, user in _OBSERVED_ROLES:
            yield width, role, user


def start_observed_menu(binary, root, catalog, vault, *, data, language, profile):
    """Close the RAW registration server before starting the three-user Telnet fixture."""
    notes, members, admins = root / "notes", root / "members", root / "admins"
    users = tuple(user for _, user in _OBSERVED_ROLES) + ("observer",)
    server = Server(str(binary), notes, members=members, catalog=catalog, options=data)
    _register_users(server, users, admins)
    return Server(
        str(binary),
        notes,
        members=members,
        catalog=catalog,
        admins=admins,
        vault=vault,
        telnet=True,
        menu=True,
        language=language,
        options=data + profile,
    )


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
