"""Rehearse FreeBSD v0.77 payload -> PR build -> v0.77 on throwaway data."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

from previous_linux_packages import (
    MANIFEST,
    SOURCE,
    SUMS,
    baseline,
    fingerprint,
    registration_evidence,
)
from deploy_policy import require

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = "liner-notes-0.77.pkg"
PACKAGE_HASH = "82826d496a8830f349dc3572b97582bd2004091697d609c6dab2c65dbe5f32f7"
PACKAGE_SIZE = 2675208
ABI = "FreeBSD:15:amd64"
# The native pkg manifest uses a different checksum encoding. Use SHA-256
# for these specific files from the signed 0.77 package on both sides.
PAYLOAD = {
    "runtime": "601e2a9929075c75f9a553ca818eddb18246a09dad2bf08b756853aee081d913",
    "dbconvert": "b077bfeac986b680a941f12818629e62f8707d50cdb3f5317e687a4951e5b7e4",
    "scripts/database_tools.py": "df7c575b66c117befe56cd6f872e647c31489523aa3b021067edf1a7289e6060",
    "scripts/maintenance.py": "d3200b24a3f74b903ce6d448d8e62f36486ec15f34c6c7bffb8176d8e1cc8619",
    "scripts/notes_compact.py": "ba1fbdd2cfe2d3e2e39dec7e730c4df82acdeb7202740706a4cd1fdce274ecf8",
    "scripts/normalized_fields.py": "9dc608f114d7e79e7cf6c7ac72b2c9bd2dd952c7921278c6315caccfa323286f",
    "scripts/structured_db.py": "faba21fe22f2d9a3a29fe2962a9e45347aca17f95f886a5e6b18ec2f1b4cbb06",
}


def verify_package(path, profile=None):
    if profile is not None:
        require(
            profile["old_version"] == "0.77"
            and profile["old_release_source_sha"] == SOURCE
            and profile["old_package_sha256"] == PACKAGE_HASH,
            "Wrong FreeBSD baseline",
        )
    require(
        fingerprint(path) == {"size": PACKAGE_SIZE, "sha256": PACKAGE_HASH},
        "FreeBSD pkg differs from the signed release",
    )


def unpack(package, directory):
    # Never install an old package into the runner. Extract just the required
    # files to fixed names without accepting paths, modes or links from tar.
    verify_package(package)

    def content(member):
        return subprocess.check_output(["tar", "-xOf", str(package), member], timeout=30)

    meta = json.loads(content("+MANIFEST"))
    require(
        (meta["name"], meta["origin"], meta["version"], meta["abi"])
        == ("liner-notes", "comms/liner-notes", "0.77", ABI),
        "Unexpected FreeBSD pkg identity",
    )
    files = {"runtime": "sbin/liner-notes", "dbconvert": "bin/liner-notes-dbconvert"}
    (directory / "scripts").mkdir()
    for name, digest in PAYLOAD.items():
        member = "/usr/local/" + files.get(name, "share/liner-notes/" + name)
        data = content(member)
        require(
            member in meta["files"] and hashlib.sha256(data).hexdigest() == digest,
            "Bad pkg payload " + name,
        )
        path = directory / name
        with path.open("xb") as stream:
            stream.write(data)
        path.chmod(0o500 if name in ("runtime", "dbconvert") else 0o400)


def display_fixture(local):
    prompt = local / "ui/rtbbs/ja/menus/password-prompt.txt"
    menu = local / "ui/mmm/en/menus/main.txt"
    for path, text in ((prompt, "局用パスワード> "), (menu, "Station MMM menu\n")):
        # jexec inherits the privileged helper's private umask. Make only
        # our new, non-secret overrides traversable by the service account.
        path.parent.mkdir(parents=True)
        directory = path.parent
        while directory != local.parent:
            directory.chmod(0o755)
            directory = directory.parent
        with path.open("xb") as stream:
            stream.write(text.encode("utf8"))
        path.chmod(0o644)
    return prompt, menu


def rehearse(folder):
    require(
        __debug__
        and os.geteuid() != 0
        and sys.platform.startswith("freebsd")
        and platform.release().startswith("15.")
        and platform.machine() == "amd64",
        "Expected an unprivileged FreeBSD 15 amd64 guest",
    )
    sys.path.insert(0, str(ROOT / "tests"))
    from test_installed_upgrade import receipt
    from test_installed_display import exercise

    with tempfile.TemporaryDirectory(prefix="previous-pkg-") as tmp:
        previous = Path(tmp)
        unpack(folder / PACKAGE, previous)
        binaries = {
            group: {name: fingerprint(build / name)["sha256"] for name in ("runtime", "dbconvert")}
            for group, build in (("old", previous), ("new", ROOT))
        }
        require(
            binaries["old"]["runtime"] != binaries["new"]["runtime"], "Expected separate builds"
        )
        receipts = [
            receipt(action, previous, release)
            for action, release in (("seed", previous), ("upgrade", ROOT), ("rollback", previous))
        ]
        registration_evidence("\n".join(receipts))
        local = previous / "display-local"
        display_fixture(local)
        exercise(ROOT / "runtime", ROOT / "resources/default", local, True)
    report = dict(
        release=platform.release(), binaries=binaries, receipts=receipts, station_display=True
    )
    with (folder / "guest.json").open("x", encoding="utf8") as output:
        json.dump(report, output)
    print("PASS FreeBSD 15 v0.77 payload, candidate build and rollback across all three stores")


def finalize(guest):
    require(
        set(guest) == {"release", "binaries", "receipts", "station_display"}
        and guest["station_display"] is True
        and re.fullmatch(r"15\.[0-9]+-[A-Za-z0-9_.-]+", guest["release"]),
        "Unexpected guest",
    )
    bins = guest["binaries"]
    require(
        set(bins) == {"old", "new"}
        and all(
            set(item) == {"runtime", "dbconvert"}
            and all(re.fullmatch("[0-9a-f]{64}", value) for value in item.values())
            for item in bins.values()
        )
        and all(value == PAYLOAD[key] for key, value in bins["old"].items())
        and bins["old"]["runtime"] != bins["new"]["runtime"],
        "Unexpected build identity",
    )
    require(
        isinstance(guest["receipts"], list) and len(guest["receipts"]) == 3,
        "Incomplete guest stages",
    )
    checks = registration_evidence("\n".join(guest["receipts"]))
    return dict(
        scope="freebsd-payload-to-source",
        package_install=False,
        abi=ABI,
        os=guest["release"],
        previous_sha=SOURCE,
        previous_version="0.77",
        previous_package_sha256=PACKAGE_HASH,
        manifest=MANIFEST,
        sums=SUMS,
        source_sha=os.environ["GITHUB_SHA"],
        run_id=os.environ["GITHUB_RUN_ID"],
        attempt=os.environ["GITHUB_RUN_ATTEMPT"],
        binaries=bins,
        registration=checks,
        station_display=True,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("fetch", "rehearse", "finalize"))
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    if args.action == "fetch":
        args.folder.mkdir()
        require(
            baseline("freebsd15", args.folder)
            == {PACKAGE: {"size": PACKAGE_SIZE, "sha256": PACKAGE_HASH}},
            "Unexpected v0.77 package",
        )
    elif args.action == "rehearse":
        rehearse(args.folder)
    else:
        result = finalize(json.loads((args.folder / "guest.json").read_bytes()))
        with (args.folder / "report.json").open("x", encoding="utf8") as output:
            json.dump(result, output, indent=2)
            output.write("\n")
