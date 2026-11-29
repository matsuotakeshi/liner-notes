#!/usr/bin/env python3
"""Verify FreeBSD/Rocky/Debian candidates belong to one exact source revision.

This reads existing CI artifacts only. It never installs, deploys or runs the
built packages. CI run origin and signing must be authenticated separately.
"""
import argparse
import hashlib
import json
import re
from pathlib import Path
from types import SimpleNamespace

from release_manifest import verify

PLATFORMS = ("freebsd15", "rocky10", "debian13")
APPARMOR_PLATFORM = "debian13-apparmor"
SOLARIS_PLATFORM = "solaris11.4-amd64"
SOLARIS_ARCHIVE = "liner-notes-solaris11.4-amd64.p5p"
HEX_SHA = re.compile(r"[0-9a-f]{40}\Z")
CHECKSUM = re.compile(r"([0-9a-f]{64})  ((?:\./)?[A-Za-z0-9_.+~:-]+)\Z")


def check_sha256sums(root, metadata):
    expected = {entry["filename"]: entry["sha256"]
                for entry in metadata["packages"].values()}
    path = root / "SHA256SUMS"
    if path.is_symlink() or not path.is_file():
        raise ValueError("Missing or linked SHA256SUMS: " + str(root))
    hashes = {}
    for line in path.read_text(encoding="ascii").splitlines():
        m = CHECKSUM.fullmatch(line)
        if not m:
            raise ValueError("Malformed SHA256SUMS entry")
        name = m.group(2).removeprefix("./")
        if name in hashes:
            raise ValueError("Duplicate checksum entry")
        hashes[name] = m.group(1)
    if hashes != expected:
        raise ValueError("SHA256SUMS does not match the candidate manifest")


def check_build_info(root, source_sha):
    path = root / "BUILD-INFO.txt"
    if path.is_symlink() or not path.is_file():
        raise ValueError("Missing or linked BUILD-INFO.txt")
    values = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        key, sep, value = line.partition("=")
        if not sep or not re.fullmatch(r"[a-z][a-z0-9_]*", key) or key in values:
            raise ValueError("Invalid or duplicate BUILD-INFO key")
        values[key] = value
    if values.get("source_sha") != source_sha:
        raise ValueError("Build provenance commit differs from release set")


def verify_solaris(folder, source_sha, version):
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError("Missing or unsafe Solaris IPS candidate directory")
    receipt = folder / "SOLARIS-PACKAGE.json"
    archive = folder / SOLARIS_ARCHIVE
    if any(path.is_symlink() or not path.is_file() for path in (receipt, archive)):
        raise ValueError("Missing or unsafe Solaris IPS archive or acceptance receipt")
    record = json.loads(receipt.read_text(encoding="ascii"))
    expected = {"source_sha": source_sha, "version": version,
                "archive": SOLARIS_ARCHIVE, "acceptance": "passed"}
    if not isinstance(record, dict) or any(record.get(key) != value for key, value in expected.items()):
        raise ValueError("Solaris IPS receipt does not match the release commit, version or acceptance")
    with archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if archive.stat().st_size == 0 or record.get("sha256") != digest:
        raise ValueError("Solaris IPS archive SHA-256 or size mismatch")
    return {"source_sha": source_sha, "version": version, "acceptance": "passed",
            "packages": {"liner-notes": {"filename": SOLARIS_ARCHIVE, "sha256": digest}}}


def verify_set(root, source_sha, require_selinux=False, *, require_solaris=False, require_apparmor=False):
    if not HEX_SHA.fullmatch(source_sha):
        raise ValueError("A complete lowercase source SHA is required")
    base = Path(root).resolve(strict=True)
    if not base.is_dir():
        raise ValueError("Release set root must be a directory")
    versions = set()
    summary = {"schema": 1, "source_sha": source_sha, "platforms": {}}
    for platform in PLATFORMS:
        folder = base / platform
        if folder.is_symlink() or not folder.is_dir():
            raise ValueError("Missing/unsafe candidate platform: " + platform)
        metadata = verify(SimpleNamespace(
            manifest=str(folder / "RELEASE-MANIFEST.json"),
            source_sha=source_sha, platform=platform, version=None))
        versions.add(metadata["version"].split("-", 1)[0])
        check_sha256sums(folder, metadata)
        check_build_info(folder, source_sha)
        summary["platforms"][platform] = {
            "version": metadata["version"],
            "packages": {
                name: {"sha256": data["sha256"], "filename": data["filename"]}
                for name, data in metadata["packages"].items()
            },
        }
    if len(versions) != 1:
        raise ValueError("Incompatible base versions across OS packages")
    summary["version"] = versions.pop()
    summary["components"] = {}
    component = base / "rocky10-selinux"
    if component.exists() or component.is_symlink():
        if component.is_symlink() or not component.is_dir():
            raise ValueError("Unsafe SELinux candidate component")
        metadata = verify(SimpleNamespace(
            manifest=str(component / "RELEASE-MANIFEST.json"),
            source_sha=source_sha, platform="rocky10-selinux", version=None))
        check_sha256sums(component, metadata)
        check_build_info(component, source_sha)
        summary["components"]["rocky10-selinux"] = {
            "source_sha": source_sha, "version": metadata["version"],
            "packages": metadata["packages"],
        }
    elif require_selinux:
        raise ValueError("Required SELinux candidate component was not generated")
    apparmor = base / APPARMOR_PLATFORM
    if require_apparmor or apparmor.exists() or apparmor.is_symlink():
        if apparmor.is_symlink() or not apparmor.is_dir():
            raise ValueError("Missing or unsafe AppArmor candidate component")
        version = summary["platforms"]["debian13"]["version"]
        metadata = verify(SimpleNamespace(
            manifest=str(apparmor / "RELEASE-MANIFEST.json"), source_sha=source_sha,
            platform=APPARMOR_PLATFORM, version=version))
        check_sha256sums(apparmor, metadata)
        check_build_info(apparmor, source_sha)
        summary["components"][APPARMOR_PLATFORM] = {
            "source_sha": source_sha, "version": version, "packages": metadata["packages"],
        }
    solaris = base / SOLARIS_PLATFORM
    if require_solaris or solaris.exists() or solaris.is_symlink():
        summary["components"][SOLARIS_PLATFORM] = verify_solaris(solaris, source_sha, summary["version"])
    return summary


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True)
    p.add_argument("--source-sha", required=True)
    p.add_argument("--output")
    p.add_argument("--require-selinux", action="store_true",
                   help="Reject a release set without its exact-SHA optional policy RPM")
    p.add_argument("--require-solaris", action="store_true",
                   help="Require an accepted, exact-version Solaris IPS archive")
    p.add_argument("--require-apparmor", action="store_true",
                   help="Require the optional AppArmor DEB matching the Debian candidate")
    args = p.parse_args()
    try:
        result = verify_set(args.root, args.source_sha, args.require_selinux,
                            require_solaris=args.require_solaris, require_apparmor=args.require_apparmor)
        if args.output:
            dest = Path(args.output)
            if dest.is_symlink() or dest.exists():
                raise ValueError("Refusing to overwrite release set receipt")
            with dest.open("x", encoding="utf-8") as stream:
                json.dump(result, stream, indent=2, sort_keys=True)
                stream.write("\n")
        print("PASS: all three OS release-candidate manifests agree on " +
              result["source_sha"] + " version " + result["version"])
        print("SELinux component: " + ("verified " + result["components"]["rocky10-selinux"]["version"]
              if "rocky10-selinux" in result["components"] else "not included; no policy RPM verified"))
        if SOLARIS_PLATFORM in result["components"]:
            print("Solaris component: verified " + result["components"][SOLARIS_PLATFORM]["version"])
    except (OSError, ValueError, UnicodeError, json.JSONDecodeError) as err:
        p.exit(1, "Release set rejected: " + str(err) + "\n")


if __name__ == "__main__":
    main()
