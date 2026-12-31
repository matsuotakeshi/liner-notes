"""Verify public v0.77 packages and run disposable Linux package transitions."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from deploy_policy import require, verify

BASE = "https://github.com/matsuotakeshi/liner-notes/releases/download/v0.77/"
SOURCE = "2cff97172faaf45931c9a89f301352737923158c"
SUMS = "2976332f594be8a02c9c726304011be9f92f79af9260ec7b9dcbb5e4ff61c335"
MANIFEST = "c47f77fd059f482caa569e0eeca555a444d7099c24de145a192b0b409f50a61b"
PUBLIC_KEY = b"""-----BEGIN PUBLIC KEY-----
MCowBQYDK2VwAyEAVg88B3ZvmE8eTyxGm4P6Bf3iqDfRgMApM2twSL5dtCM=
-----END PUBLIC KEY-----
"""
PACKAGES = ("liner-notes", "liner-notes-link", "liner-notes-web")


def download(path, limit):
    subprocess.run(
        [
            "curl",
            "--proto",
            "=https",
            "--proto-redir",
            "=https",
            "-fsSL",
            "--retry",
            "3",
            "--max-time",
            "120",
            "--max-filesize",
            str(limit),
            "-o",
            str(path),
            BASE + path.name,
        ],
        check=True,
    )


def fingerprint(path):
    require(path.is_file() and not path.is_symlink(), "Missing regular file " + path.name)
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"size": path.stat().st_size, "sha256": digest}


def baseline(platform, root, fetch=download):
    require(platform in ("debian13", "rocky10", "freebsd15"), "Unknown target")
    for name, pin in (("SHA256SUMS", SUMS), ("DEPLOYMENT-MANIFEST.json", MANIFEST)):
        fetch(root / name, 65536)
        require(fingerprint(root / name)["sha256"] == pin, "Unexpected " + name)
    document = verify(json.loads((root / "DEPLOYMENT-MANIFEST.json").read_bytes()), PUBLIC_KEY)
    require(
        document["source_sha"] == SOURCE and document["tag"] == "v0.77", "Wrong baseline release"
    )
    checks = dict(
        line.split("  ", 1)[::-1]
        for line in (root / "SHA256SUMS").read_text(encoding="utf8").splitlines()
    )
    expected = {}
    names = ("liner-notes",) if platform == "freebsd15" else PACKAGES
    for name in names:
        info = document["platforms"][platform][name]
        expected[info["filename"]] = {k: info[k] for k in ("sha256", "size")}
    if platform == "debian13":
        # Optional policy DEB is in the pinned sums, outside the CD envelope.
        name = "liner-notes-apparmor_0.77-1_all.deb"
        expected[name] = {"size": 30776, "sha256": checks[name]}
    for name, record in expected.items():
        require(
            Path(name).name == name and checks[name] == record["sha256"],
            "Inconsistent release metadata",
        )
        fetch(root / name, record["size"])
        require(fingerprint(root / name) == record, "Package mismatch " + name)
    return expected


def registration_evidence(output):
    """Require one complete receipt per stage. Never publish raw station output."""
    required = {
        "seed": ["pending", "login_denied"],
        "upgrade": [
            "pending",
            "login_denied",
            "approved",
            "mmm",
            "next_id",
            "restored_profile",
            "review_denied",
            "mash",
        ],
        "rollback": [
            "pending",
            "login_denied",
            "original_unchanged",
            "rollback_next_id",
            "rollback_relogin",
            "candidate_unchanged",
        ],
    }
    lines = output.splitlines()
    require(len(lines) == len(required), "Incomplete package rehearsal")
    evidence = {}
    for (stage, checks), line in zip(required.items(), lines):
        expected = {mode: checks for mode in ("journal", "sqlite", "structured")}
        receipt = json.loads(line)
        require(receipt == {"stage": stage, "checks": expected}, "Invalid receipt for " + stage)
        evidence[stage] = receipt["checks"]
    return evidence


def rehearse(args, old, packages):
    output = subprocess.check_output(
        [
            "docker",
            "run",
            "--rm",
            "-v",
            f"{args.source}:/build/liner-notes:ro",
            "-w",
            "/build/liner-notes",
            "-v",
            f"{old}:/out:ro",
            "-v",
            f"{packages}:/next:ro",
            "-e",
            "CI_PREVIOUS_PACKAGE=1",
            args.image,
            "bash",
            "ci/test-previous-linux.sh",
            args.platform,
        ]
    )
    return registration_evidence(output)


def _fingerprints(directory):
    return {path.name: fingerprint(path) for path in directory.iterdir()}


def _stage_distribution(platform, candidate, files):
    """Copy only packages for the target and measure the bytes in the clean directory."""
    files.mkdir()
    suffix = "*.deb" if platform == "debian13" else "*.rpm"
    sources = list(candidate.glob(suffix))
    if platform == "debian13":
        sources.extend((candidate / "apparmor").glob(suffix))
    for source in sources:
        fingerprint(source)
        with source.open("rb") as src, (files / source.name).open("xb") as dst:
            shutil.copyfileobj(src, dst)
    return _fingerprints(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=("debian13", "rocky10"))
    parser.add_argument("image")
    parser.add_argument("source", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("--candidate", type=Path)
    args = parser.parse_args()
    old, new = args.work / "old", args.work / "next"
    old.mkdir()
    original = baseline(args.platform, old)
    candidate = _fingerprints(new)
    require(len(original) == len(candidate), "Incomplete upgrade revision")
    evidence = rehearse(args, old, new)
    distribution = None
    if args.candidate:
        # Keep the revision-only rehearsal. Exercise the actual packages in
        # another clean container, never mixing them with the revision fixture.
        files = args.work / "distribution"
        distribution = _stage_distribution(args.platform, args.candidate, files)
        require(len(distribution) == len(original), "Incomplete distribution candidate")
        require(rehearse(args, old, files) == evidence, "Distribution registration differs")
    report = dict(
        scope="disposable-package-rehearsal",
        platform=args.platform,
        image=args.image,
        previous_sha=SOURCE,
        release="v0.77",
        manifest=MANIFEST,
        sums=SUMS,
        previous=original,
        candidate_sha=os.environ["GITHUB_SHA"],
        distribution=distribution,
        test_revision=candidate,
        run_id=os.environ["GITHUB_RUN_ID"],
        attempt=os.environ["GITHUB_RUN_ATTEMPT"],
        systemd=False,
        storage=list(evidence["upgrade"]),
        registration=evidence,
        upgrade=True,
        local_overrides=True,
        rollback_from_previous_backup=True,
    )
    (args.work / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
