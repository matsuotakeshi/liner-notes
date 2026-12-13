"""Read-only checks of installed display resources in disposable package tests."""
import argparse
import hashlib
from pathlib import Path
import stat

STANDARD = Path(__file__).resolve().parents[1] / "resources/default"


def catalog(root):
    if not stat.S_ISDIR(root.lstat().st_mode):
        raise ValueError(f"Not a real display directory: {root}")
    files = {}
    for path in sorted(root.rglob("*")):
        mode = path.lstat().st_mode
        if stat.S_ISDIR(mode):
            continue
        if not stat.S_ISREG(mode):
            raise ValueError(f"Unexpected display entry: {path}")
        if path.suffix == ".txt":
            files[path.relative_to(root)] = hashlib.sha256(path.read_bytes()).hexdigest()
    return files


def check_payload(display, *, removed=False, standard=STANDARD):
    if removed:
        if display.is_symlink() or (display.exists() and catalog(display)):
            raise ValueError("Standard display payload retained after removal")
        return
    expected = catalog(standard)
    actual = catalog(display)
    for name in sorted(expected.keys() | actual.keys()):
        if expected.get(name) != actual.get(name):
            raise ValueError(f"Missing, modified or unexpected display file: {name}")
    if not expected:
        raise ValueError("Empty standard display payload")
    print(f"PASS {len(actual)} standard display files match the source tree")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--removed", action="store_true")
    args = parser.parse_args()
    check_payload(Path("/usr/share/liner-notes/display"), removed=args.removed)
