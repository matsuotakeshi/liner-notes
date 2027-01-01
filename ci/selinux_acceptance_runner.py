#!/usr/bin/env python3
"""Acquire the Rocky CI guest and retain only the RPM actually tested there."""

import base64
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from native_ci import ROOT, TARGETS, require_trusted_main, ssh_options, vm_scope

HELPERS = {
    "/usr/local/libexec/liner-notes-ci-selinux": "ci/selinux_rpm_root.py",
    "/usr/local/libexec/liner-notes-ci/selinux_root.py": "ci/selinux_root.py",
}
RPM_MARKER = b"LINER_SELINUX_RPM "
RPM_LIMIT = 1024 * 1024


def _read_response(stream, directory):
    """Log diagnostics without the binary payload and retain the final receipt line."""
    encoded = None
    last_line = b""
    with (directory / "rocky.txt").open("ab") as log:
        for line in stream:
            if line.startswith(RPM_MARKER):
                if encoded is not None or len(line) > 2 * RPM_LIMIT:
                    raise ValueError("Invalid Rocky RPM transport")
                encoded = line[len(RPM_MARKER) :].rstrip(b"\r\n")
            else:
                log.write(line)
                last_line = line
    return encoded, last_line


def _verified_rpm(receipt, encoded, sha):
    """Check the acceptance result and package identity before creating any files."""
    if (
        not encoded
        or receipt["source_sha"] != sha
        or receipt["enforcing"] is not True
        or receipt["acceptance"] != "success"
    ):
        raise ValueError("Missing exact-main Enforcing package receipt")
    version = receipt["policy_version"]
    filename = receipt["rpm_filename"]
    if (
        not re.fullmatch(r"[0-9][A-Za-z0-9.+~_-]*\.el10", version)
        or filename != f"liner-notes-selinux-{version}.noarch.rpm"
    ):
        raise ValueError("Unexpected Rocky policy package identity")
    rpm = base64.b64decode(encoded, validate=True)
    if (
        not 0 < len(rpm) <= RPM_LIMIT
        or len(rpm) != receipt["rpm_size"]
        or hashlib.sha256(rpm).hexdigest() != receipt["rpm_sha256"]
    ):
        raise ValueError("Transported RPM does not match the tested RPM")
    return filename, rpm


def save_response(stream, directory, sha, status):
    """Keep diagnostics on failure and publish candidate bytes only after success."""
    encoded, last_line = _read_response(stream, directory)
    status.check_returncode()
    receipt = json.loads(last_line)
    filename, rpm = _verified_rpm(receipt, encoded, sha)
    candidate = directory / "candidate"
    candidate.mkdir(mode=0o700)
    with (candidate / filename).open("xb") as destination:
        destination.write(rpm)
    with (candidate / "SELINUX-ACCEPTANCE.json").open("x", encoding="utf-8") as destination:
        json.dump(receipt, destination, indent=2)
        destination.write("\n")


def _check_installed_helpers(ssh, expected, directory):
    """Compare both installed helpers in order before running the acceptance command."""
    with (directory / "rocky.txt").open("xb") as log:
        checksum = subprocess.run(
            [*ssh, "sha256sum " + " ".join(HELPERS)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=log,
            check=True,
            timeout=60,
        )
        if checksum.stdout.decode("ascii").splitlines() != expected:
            raise ValueError("Rocky CI SELinux helper differs from the reviewed source")


def run_rocky(sha, directory):
    """Read local digests before leasing the guest and keep both SSH calls in one lease."""
    host, key = TARGETS["rocky"]
    ssh = ["ssh", *ssh_options(key), host]
    expected = [
        hashlib.sha256((ROOT / source).read_bytes()).hexdigest() + "  " + path
        for path, source in HELPERS.items()
    ]
    directory.mkdir(mode=0o700)
    with vm_scope("rocky"), tempfile.TemporaryFile() as response:
        _check_installed_helpers(ssh, expected, directory)
        status = subprocess.run(
            [*ssh, f"sudo -n /usr/local/libexec/liner-notes-ci-selinux {sha}"],
            stdin=subprocess.DEVNULL,
            stdout=response,
            stderr=subprocess.STDOUT,
            check=False,
            timeout=1800,
        )
        response.seek(0)
        save_response(response, directory, sha, status)


def main():
    sha = os.environ.get("GITHUB_SHA", "")
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    require_trusted_main(os.environ, sha, head)
    run_rocky(sha, Path(os.environ["RUNNER_TEMP"]) / "selinux-inventory")


if __name__ == "__main__":
    main()
