"""Shared command-line options and screen index for Telnet menu captures."""

import argparse
import json
from pathlib import Path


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


def write_screen_index(output, records):
    if output:
        (output / "screens.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")
