"""Recover Rocky 10 mirror discovery in disposable CI containers only."""

import os
from pathlib import Path
import platform
import re
import subprocess
import sys


REPOSITORIES = {"baseos": "BaseOS", "appstream": "AppStream", "extras": "extras", "crb": "CRB"}
MIRROR_ERROR = re.compile(
    r"^Error: Failed to download metadata for repo '([^']+)': Cannot prepare internal mirrorlist:",
    re.MULTILINE,
)
ROCKY_LIST = re.compile(r"mirrorlist\s*=\s*https://mirrors\.rockylinux\.org/mirrorlist\?\S+")


def use_direct_url(directory, repo):
    """Replace just the failing Rocky mirrorlist, retaining keys, GPG and TLS settings."""
    url = f"https://dl.rockylinux.org/pub/rocky/10/{REPOSITORIES[repo]}/$basearch/os/"
    matches = []
    for path in directory.glob("*.repo"):
        if path.is_symlink() or not path.is_file():
            continue
        lines = path.read_text(encoding="utf-8").splitlines(keepends=True)
        active = False
        for index, line in enumerate(lines):
            value = line.strip()
            if value.startswith("["):
                active = value == f"[{repo}]"
            elif active and ROCKY_LIST.fullmatch(value):
                matches.append((path, lines, index))
    if len(matches) != 1:
        raise RuntimeError(f"Expected one official mirrorlist for {repo}")
    path, lines, index = matches[0]
    print(f"Rocky CI: mirrorlist unavailable for {repo}, using {url}", file=sys.stderr)
    lines[index] = f"baseurl={url}\n"
    path.write_text("".join(lines), encoding="utf-8")


def prepare(directory):
    """Prime metadata before any transaction. Never replay package installation."""
    switched = set()
    while True:
        result = subprocess.run(
            ["dnf", "makecache"],
            env={**os.environ, "LC_ALL": "C"},
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
        )
        print(result.stdout, end="", file=sys.stderr)
        if result.returncode == 0:
            return 0
        failure = MIRROR_ERROR.search(result.stdout)
        if not failure or failure[1] not in REPOSITORIES or failure[1] in switched:
            return result.returncode
        use_direct_url(directory, failure[1])
        switched.add(failure[1])


def main():
    if (
        os.environ.get("CI_DISPOSABLE_ROCKY") != "1"
        or not Path("/.dockerenv").is_file()
        or Path("/run/systemd/system").exists()
        or os.geteuid() != 0
        or platform.machine() != "x86_64"
    ):
        sys.exit("Expected a disposable x86_64 Rocky CI container")
    release = platform.freedesktop_os_release()
    if release["ID"] != "rocky" or release["VERSION_ID"].split(".")[0] != "10":
        sys.exit("Expected Rocky Linux 10")
    return prepare(Path("/etc/yum.repos.d"))


if __name__ == "__main__":
    sys.exit(main())
