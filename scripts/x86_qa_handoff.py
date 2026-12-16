"""Export fixed, administrator-reviewed QA inputs from the CI parent to Actions."""

import argparse
import re
import shutil
import stat
from pathlib import Path

from x86_ports_acceptance import PORTS, release_filename

INBOX = Path("/var/lib/liner-notes-ci/x86-acceptance")
LOCAL_FILES = {
    "freebsd14-i386": [
        "SERVICES.json",
        "SIGNED-LINK.json",
        "dependencies.json",
        *["ports-packages/" + release_filename(name) for name in PORTS],
    ],
    "debian12-i386": ["SERVICES.json", "FRESH.json", "UPGRADE.json"],
    "opensuse-tumbleweed-i586": ["SERVICES.json", "SYSTEMD-CHECKPOINTS.txt"],
}


def collect(source_sha, output):
    if not re.fullmatch(r"[0-9a-f]{40}", source_sha):
        raise ValueError("A full lowercase source SHA is required")
    output.mkdir(mode=0o700)
    for platform, names in LOCAL_FILES.items():
        for name in names:
            path = INBOX / source_sha / platform / name
            # Immutable to the runner at every path component, including the file.
            for parent in path.parents:
                info = parent.lstat()
                if not stat.S_ISDIR(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o022:
                    raise ValueError("Unsafe evidence directory")
            info = path.lstat()
            limit = 128 * 1024 * 1024 if name.endswith(".pkg") else 2 * 1024 * 1024
            if (
                not stat.S_ISREG(info.st_mode)
                or info.st_uid != 0
                or info.st_mode & 0o022
                or info.st_nlink != 1
                or not 0 < info.st_size <= limit
            ):
                raise ValueError("Unsafe evidence file: " + name)
            target = output / platform / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with path.open("rb") as src, target.open("xb") as dest:
                shutil.copyfileobj(src, dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_sha")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    collect(args.source_sha, args.output)
