"""List the installed ja/en terminal display definitions and their source references."""

import argparse
import csv
import io
import re
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
DEFAULTS = ROOT / "resources/default"
REPORT = ROOT / "docs/development/core/DISPLAY_MENU_RESOURCES.tsv"


def read(path):
    return path.read_text(encoding="utf-8")


def guide_names():
    definitions = read(SRC / "display_guides.def")
    names = re.findall(r"^DISPLAY_GUIDE\((\w+)\)$", definitions, re.M)
    names += [
        ("RT_" if kind == "ERROR" else "RT_RESULT_") + name
        for kind, name in re.findall(r"^RT_(ERROR|RESULT)\((\w+)\)$", definitions, re.M)
    ]
    return {"GUIDE_" + name for name in names}


def _registered_profiles():
    # Session registration order is also the public UI selection order.
    adapters = re.findall(
        r"\bconfig\s*\.\s*adapters\s*\[\s*(\d+)\s*\]\s*=\s*session_ui_(\w+)\s*\(\s*\)\s*;",
        read(SRC / "session_ui.c"),
    )
    if [int(slot) for slot, _ in adapters] != list(range(len(adapters))):
        raise ValueError("UI registration slots must follow selection order")
    profiles = [name.replace("_", "-") for _, name in adapters]
    installed = {p.name for p in (DEFAULTS / "ui").iterdir() if p.is_dir()}
    if set(profiles) != installed or len(profiles) != len(installed):
        raise ValueError("registered UI and packaged UI directories disagree")
    return profiles


def _file_screens(source):
    # The formatting baseline predates extraction of the screen table.
    registry = read(SRC / "display_registry.inc") if "display_registry.inc" in source else source
    table = re.split(r"\bfiles\s*\[\s*DISPLAY_SCREEN_COUNT\s*\]\s*=\s*\{", registry, maxsplit=1)[1]
    table = re.split(r"\}\s*;", table, maxsplit=1)[0]
    return dict(re.findall(r'\[\s*(DISPLAY_\w+)\s*\]\s*=\s*"([^"]+)"', table))


def _message_names(source):
    names = re.split(r"\bmessage_names\s*\[\s*\]\s*=\s*\{", source, maxsplit=1)[1]
    names = re.split(r"#\s*define\b", names, maxsplit=1)[0]
    return re.findall(r'"([A-Z][A-Z_0-9]+)"', names)


def _declared_screens():
    enum = re.split(r"\btypedef\s+enum\s*\{", read(SRC / "display_resources.h"), maxsplit=1)[1]
    enum = re.split(r"#\s*define\s+DISPLAY_GUIDE\b", enum, maxsplit=1)[0]
    return re.findall(r"\bDISPLAY_[A-Z0-9_]+\b", enum)


def registrations():
    profiles = _registered_profiles()
    source = read(SRC / "display_resources.c")
    screens = _file_screens(source)
    names = _message_names(source)
    messages = names + sorted(guide_names())
    rt_errors = shipped(DEFAULTS / "ui/rtbbs/en")
    for name in messages:
        screens["DISPLAY_" + name] = (
            "errors.txt#" if "errors.txt#" + name in rt_errors else "messages.txt#"
        ) + name
    symbols = _declared_screens()
    declared = set(symbols)
    declared.update("DISPLAY_" + name for name in messages if name.startswith("GUIDE_"))
    if declared != set(screens):
        raise ValueError(
            "display enum and resource registry disagree: " + str(sorted(declared ^ set(screens)))
        )
    # The C lookup adds the array index to DISPLAY_LANGUAGE_CHANGED. Only the
    # suffix generated from display_guides.def is shared by both declarations.
    start = symbols.index("DISPLAY_LANGUAGE_CHANGED")
    if symbols[start:] != ["DISPLAY_" + name for name in names]:
        raise ValueError("display message order differs from DisplayScreen")
    return profiles, screens


def shipped(directory):
    entries = set()
    for path in directory.rglob("*.txt"):
        key = path.relative_to(directory).as_posix()
        if key in ("errors.txt", "messages.txt"):
            entries.update(
                key + "#" + line.partition("=")[0]
                for line in read(path).splitlines()
                if line.strip() and not line.lstrip().startswith("#")
            )
        else:
            entries.add(key)
    return entries


def greeting_source(directory, catalog, hour):
    for offset in range(24):
        candidate = (hour - offset) % 24
        name = f"greeting-{candidate:02}.txt"
        if name in catalog and (directory / name).read_bytes().removeprefix(b"\xef\xbb\xbf"):
            return candidate
    return None


def _screen_references():
    refs = defaultdict(set)
    for path in sorted(SRC.glob("*.c")):
        # Catalog definitions and stock eligibility do not request screen output.
        if path.name in {"display_resources.c", "display_stock.c"}:
            continue
        for symbol in set(re.findall(r"\bDISPLAY_[A-Z0-9_]+\b", read(path))):
            refs[symbol].add(path.name)
    for kind, name in re.findall(
        r"^RT_(ERROR|RESULT)\((\w+)\)$", read(SRC / "display_guides.def"), re.M
    ):
        symbol = ("DISPLAY_GUIDE_RT_" if kind == "ERROR" else "DISPLAY_GUIDE_RT_RESULT_") + name
        refs[symbol].add("session_display.c")
    # The session chooses the starting ID from the local hour at login.
    for hour in range(24):
        refs[f"DISPLAY_GREETING_{hour:02}"].update(refs["DISPLAY_GREETING_00"])
    return refs


def _resource_origin(symbol, key, name, lang, scopes, catalogs):
    if symbol.startswith("DISPLAY_GREETING_"):
        hour = int(symbol[-2:])
        for scope, label in ((name, "UI"), ("common", "共通")):
            source = greeting_source(scopes[scope] / lang, catalogs[scope, lang], hour)
            if source is not None:
                return f"{label}({source:02})"
        return "―"
    if key in catalogs[name, lang]:
        return "UI"
    if key in catalogs["common", lang]:
        return "共通"
    return "―"


def report():
    profiles, screens = registrations()
    refs = _screen_references()
    scopes = {"common": DEFAULTS / "common"}
    scopes.update({name: DEFAULTS / "ui" / name for name in profiles})
    catalogs = {
        (name, lang): shipped(root / lang) for name, root in scopes.items() for lang in ("ja", "en")
    }
    unregistered = set.union(*catalogs.values()) - set(screens.values())
    if unregistered:
        raise ValueError("unregistered packaged resources: " + ", ".join(sorted(unregistered)))

    output = io.StringIO()
    writer = csv.writer(output, delimiter="\t", lineterminator="\n")
    writer.writerow(
        ["表示ID", "相対パスまたはカタログ項目", "Cの直接参照（定義表を除く）", *profiles]
    )
    for symbol, key in sorted(screens.items(), key=lambda item: (item[1], item[0])):
        cells = []
        for name in profiles:
            origins = [
                _resource_origin(symbol, key, name, lang, scopes, catalogs) for lang in ("ja", "en")
            ]
            cells.append(origins[0] if origins[0] == origins[1] else "/".join(origins))
        writer.writerow([symbol, key, ", ".join(sorted(refs[symbol])), *cells])
    return output.getvalue()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify the checked-in inventory")
    args = parser.parse_args()
    contents = report()
    if args.check:
        if contents != read(REPORT):
            raise SystemExit(
                "Display inventory differs. Run python3 tests/display_menu_inventory.py"
            )
    else:
        REPORT.write_bytes(contents.encode("utf-8"))
