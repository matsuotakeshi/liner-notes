#!/usr/bin/env python3
"""Check the actual service identity capabilities in an openSUSE RPM set."""

from pathlib import Path
import subprocess
import sys

OWNERS = {
    "user(liner_notes)": "liner-notes",
    "group(liner_notes)": "liner-notes",
    "group(liner_notes_linkctl)": "liner-notes",
    "user(liner_notes_web)": "liner-notes-web",
    "group(liner_notes_web)": "liner-notes-web",
    "user(liner_notes_link)": "liner-notes-link",
}


def header(path, query):
    return subprocess.check_output(["rpm", "-qp", "--qf", query, str(path)], text=True)


def identities(path, tag):
    names = header(path, "[%{" + tag + "}\\n]").splitlines()
    return [name for name in names if name.startswith(("group(liner_notes", "user(liner_notes"))]


def verify(paths):
    providers = {}
    required = set()
    for path in paths:
        package = header(path, "%{NAME}")
        for name in identities(path, "PROVIDENAME"):
            if name in providers:
                raise ValueError(f"Duplicate {name} provider: {providers[name]} and {package}")
            providers[name] = package
        required.update(identities(path, "REQUIRENAME"))
    if providers != OWNERS:
        raise ValueError(
            f"Unexpected RPM service identity providers: {providers}, expected {OWNERS}"
        )
    missing = required.difference(providers)
    if missing:
        raise ValueError(f"Unsatisfied RPM service identities: {sorted(missing)}")
    print("Verified service identity providers and requirements in the built RPM headers")


if __name__ == "__main__":
    verify([Path(arg) for arg in sys.argv[1:]])
