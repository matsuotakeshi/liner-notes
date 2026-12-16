#!/usr/bin/env python3
"""Exercise the published policy RPM upgrade in a disposable Rocky userspace."""

import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

# This hosted job imports from the reviewed checkout mounted read-only in the container.
from selinux_rpm_root import run_policy_rpm

NAME = "liner-notes-selinux"
POLICY = Path("/usr/share/selinux/packages/liner_notes.pp")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def output(*args, cwd=None):
    return subprocess.check_output(args, cwd=cwd, text=True).strip()


def check_installed(version):
    if output("rpm", "-q", "--qf", "%{VERSION}-%{RELEASE}", NAME) != version:
        raise ValueError("Wrong installed policy RPM")
    policy_hash = digest(POLICY)
    with tempfile.TemporaryDirectory() as tmp:
        output("semodule", "-X", "200", "--hll", "-E", "liner_notes", cwd=tmp)
        if digest(Path(tmp) / "liner_notes.pp") != policy_hash:
            raise ValueError("RPM scriptlets did not register the installed policy")
    return policy_hash


def main(old_rpm, directory):
    os_info = platform.freedesktop_os_release()
    if (
        not Path("/.dockerenv").is_file()
        or os.environ.get("CI_SELINUX_DISPOSABLE") != "1"
        or os_info.get("ID") != "rocky"
        or os_info.get("VERSION_ID") != "10.3"
    ):
        raise ValueError("Expected an isolated Rocky 10.3 container")
    original = json.loads((directory / "SELINUX-ACCEPTANCE.json").read_bytes())
    package = directory / original["rpm_filename"]
    new_version = original["policy_version"]
    old_version = output("rpm", "-qp", "--qf", "%{VERSION}-%{RELEASE}", old_rpm)
    if (
        original["source_sha"] != os.environ["SOURCE_SHA"]
        or original["rpm_sha256"] != digest(package)
        or old_version == new_version
        or output("rpm", "-qp", "--qf", "%{NAME}", old_rpm) != NAME
    ):
        raise ValueError("Candidate or upgrade baseline mismatch")
    if subprocess.run(["rpm", "-q", NAME], stdout=subprocess.DEVNULL).returncode != 1:
        raise ValueError("Expected an empty RPM baseline")
    run_policy_rpm(os.environ, "-i", old_rpm)
    old_policy_hash = check_installed(old_version)
    subprocess.run(
        [
            "semanage",
            "fcontext",
            "-a",
            "-t",
            "var_lib_t",
            "/var/lib/liner-notes-upgrade-fixture(/.*)?",
        ],
        check=True,
    )
    local = output("semanage", "fcontext", "-l", "-C")
    run_policy_rpm(os.environ, "-U", package)
    new_hash = check_installed(new_version)
    if new_hash != original["policy_sha256"] or output("semanage", "fcontext", "-l", "-C") != local:
        raise ValueError("Upgrade changed the tested module or an administrator's label rules")
    run_policy_rpm(os.environ, "-e", NAME)
    if (
        any("liner_notes" in line.split() for line in output("semodule", "-lfull").splitlines())
        or output("semanage", "fcontext", "-l", "-C") != local
    ):
        raise ValueError("Policy removal left a module or changed local file contexts")
    receipt = dict(
        source_sha=original["source_sha"],
        previous_tag="v0.76.4",
        previous_version=old_version,
        previous_rpm_sha256=digest(old_rpm),
        previous_policy_sha256=old_policy_hash,
        candidate_version=new_version,
        candidate_rpm_sha256=digest(package),
        candidate_policy_sha256=new_hash,
        rocky_version=os_info["VERSION_ID"],
        base_policy_nevra=output("rpm", "-q", "selinux-policy-targeted"),
        upgrade=True,
    )
    with (directory / "SELINUX-UPGRADE.json").open("x", encoding="utf-8") as f:
        json.dump(receipt, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(strict=True), Path(sys.argv[2]).resolve(strict=True))
