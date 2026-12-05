#!/usr/bin/env python3
"""Acquire the Rocky CI guest for the reviewed-main SELinux acceptance."""

import hashlib
import os
from pathlib import Path
import subprocess

from native_ci import ROOT, TARGETS, require_trusted_main, ssh_options, vm_scope


def run_rocky(sha, directory):
    host, key = TARGETS["rocky"]
    ssh = ["ssh", *ssh_options(key), host]
    helper = "/usr/local/libexec/liner-notes-ci-selinux"
    expected = hashlib.sha256((ROOT / "ci/selinux_root.py").read_bytes()).hexdigest()

    directory.mkdir(mode=0o700)
    with (directory / "rocky.txt").open("xb") as log, vm_scope("rocky"):
        checksum = subprocess.run(
            [*ssh, f"sha256sum {helper}"],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=log,
            check=True, timeout=60,
        )
        actual = checksum.stdout.split(maxsplit=1)
        if not actual or actual[0] != expected.encode("ascii"):
            raise ValueError("Rocky CI SELinux helper differs from the reviewed source")
        subprocess.run(
            [*ssh, f"sudo -n {helper} {sha}"],
            stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
            check=True, timeout=1800,
        )


def main():
    sha = os.environ.get("GITHUB_SHA", "")
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    require_trusted_main(os.environ, sha, head, "rocky")
    run_rocky(sha, Path(os.environ["RUNNER_TEMP"]) / "selinux-inventory")


if __name__ == "__main__":
    main()
