#!/usr/bin/env python3
"""Create/verify release-candidate SHA256 manifests. Never deploy or modify hosts."""

import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path

SCHEMA = 1
PLATFORMS = {
    "debian13": {
        "liner-notes": r"liner-notes_[0-9][A-Za-z0-9.+~:-]*_amd64\.deb",
        "liner-notes-web": r"liner-notes-web_[0-9][A-Za-z0-9.+~:-]*_all\.deb",
        "liner-notes-link": r"liner-notes-link_[0-9][A-Za-z0-9.+~:-]*_all\.deb",
    },
    "debian13-apparmor": {
        "liner-notes-apparmor": r"liner-notes-apparmor_[0-9][A-Za-z0-9.+~:-]*_all\.deb"
    },
    "rocky10": {
        "liner-notes": r"liner-notes-[0-9][A-Za-z0-9.+~:-]*\.x86_64\.rpm",
        "liner-notes-web": r"liner-notes-web-[0-9][A-Za-z0-9.+~:-]*\.x86_64\.rpm",
        "liner-notes-link": r"liner-notes-link-[0-9][A-Za-z0-9.+~:-]*\.x86_64\.rpm",
    },
    "freebsd15": {"liner-notes": r"liner-notes-[0-9][A-Za-z0-9.+~:-]*\.pkg"},
    "freebsd14-i386": {"liner-notes": r"liner-notes-[0-9][A-Za-z0-9.+~:-]*-freebsd14-i386\.pkg"},
    "debian12-i386": {
        "liner-notes": r"liner-notes_[0-9][A-Za-z0-9.+~:-]*~deb12_i386\.deb",
        **{
            f"liner-notes-{role}": rf"liner-notes-{role}_[0-9][A-Za-z0-9.+~:-]*~deb12_all\.deb"
            for role in ("web", "link", "apparmor")
        },
    },
    "opensuse-tumbleweed-i586": {
        "liner-notes": r"liner-notes-[0-9][A-Za-z0-9.+~:-]*\.suse\.i586\.rpm",
        **{
            f"liner-notes-{role}": rf"liner-notes-{role}-[0-9][A-Za-z0-9.+~:-]*\.suse\.noarch\.rpm"
            for role in ("web", "link", "apparmor")
        },
    },
    # A separate optional component, not a fourth required operating system.
    "rocky10-selinux": {
        "liner-notes-selinux": r"liner-notes-selinux-[0-9][A-Za-z0-9.+~:-]*\.noarch\.rpm"
    },
}


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def artifact(root, filename):
    if (
        not isinstance(filename, str)
        or filename != Path(filename).name
        or filename in ("", ".", "..")
    ):
        raise ValueError("Invalid artifact filename")
    path = root / filename
    if (
        path.is_symlink()
        or not path.is_file()
        or path.parent.resolve() != root
        or not path.stat().st_size
    ):
        raise ValueError("Missing, empty or unsafe artifact " + filename)
    return path


def _manifest_identity(doc):
    if not isinstance(doc, dict) or set(doc) != {
        "schema",
        "platform",
        "version",
        "source_sha",
        "packages",
    }:
        raise ValueError("Invalid manifest schema")
    if type(doc["schema"]) is not int or doc["schema"] != SCHEMA:
        raise ValueError("Unsupported release manifest version")
    platform, version, source = doc["platform"], doc["version"], doc["source_sha"]
    if (
        not isinstance(platform, str)
        or platform not in PLATFORMS
        or not isinstance(version, str)
        or not re.fullmatch(r"[0-9][A-Za-z0-9.+~:-]*", version)
    ):
        raise ValueError("Invalid platform or package version")
    if not isinstance(source, str) or not re.fullmatch(r"[0-9a-f]{40}", source):
        raise ValueError("Invalid full source SHA")
    return platform, version


def _check_package_entry(platform, version, name, item):
    if not isinstance(item, dict) or set(item) != {"filename", "size", "sha256"}:
        raise ValueError("Invalid package entry")
    filename = item["filename"]
    if not isinstance(filename, str) or not re.fullmatch(PLATFORMS[platform][name], filename):
        raise ValueError("Unexpected package filename / architecture for " + name)
    if not filename_matches_version(platform, name, filename, version):
        raise ValueError("Package filename and manifest version differ for " + name)
    if type(item["size"]) is not int or item["size"] < 1:
        raise ValueError("Invalid package size")
    if not isinstance(item["sha256"], str) or not re.fullmatch(r"[0-9a-f]{64}", item["sha256"]):
        raise ValueError("Invalid checksum")


def schema(doc):
    platform, version = _manifest_identity(doc)
    packages = doc["packages"]
    if not isinstance(packages, dict) or set(packages) != set(PLATFORMS[platform]):
        raise ValueError("Missing or unknown binary package")
    for name, item in packages.items():
        _check_package_entry(platform, version, name, item)


def filename_matches_version(platform, name, filename, version):
    """The CI records Rocky's distro suffix separately from the BBS version."""
    if platform in ("freebsd15", "freebsd14-i386"):
        suffix = "-freebsd14-i386.pkg" if platform == "freebsd14-i386" else ".pkg"
        return filename == f"{name}-{version}{suffix}"
    if platform.startswith("debian"):
        return filename.rsplit("_", 1)[0] == f"{name}_{version}"
    stem = filename.rsplit(".", 2)[0]
    expected = f"{name}-{version}"
    if platform == "rocky10":
        return stem in (expected, expected + ".el10")
    return stem == expected


def verify_component_rpm(doc, root):
    """Read real RPM headers; policy versions are independent from the BBS."""
    if doc["platform"] != "rocky10-selinux":
        return
    filename = doc["packages"]["liner-notes-selinux"]["filename"]
    if filename != "liner-notes-selinux-" + doc["version"] + ".noarch.rpm":
        raise ValueError("Policy RPM filename and version differ")
    path = artifact(root, filename)
    try:
        result = subprocess.run(
            ["rpm", "-qp", "--qf", "%{NAME}|%{VERSION}-%{RELEASE}|%{ARCH}", str(path)],
            capture_output=True,
            text=True,
            check=False,
            timeout=30,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise ValueError("RPM metadata inspection is unavailable") from error
    if (
        result.returncode != 0
        or result.stdout.strip() != "liner-notes-selinux|" + doc["version"] + "|noarch"
    ):
        raise ValueError("Policy RPM name, version or architecture differs from manifest")


def _parse_package_arguments(args):
    names = {}
    for entry in args.package:
        name, delimiter, filename = entry.partition("=")
        if not delimiter or name in names:
            raise ValueError("Invalid or duplicate --package")
        names[name] = filename
    if set(names) != set(PLATFORMS[args.platform]):
        raise ValueError("Incomplete package set")
    return names


def write_release_json(output, doc, *, label):
    """Create one new manifest or receipt without replacing a previous result."""
    if output.is_symlink() or output.exists():
        raise ValueError(f"Refusing to overwrite {label}")
    with output.open("x", encoding="utf-8") as stream:
        json.dump(doc, stream, indent=2, sort_keys=True)
        stream.write("\n")


def create(args):
    root = Path(args.directory).resolve(strict=True)
    if not root.is_dir():
        raise ValueError("Missing artifact directory")
    names = _parse_package_arguments(args)
    packages = {}
    for name, filename in sorted(names.items()):
        path = artifact(root, filename)
        packages[name] = {"filename": filename, "size": path.stat().st_size, "sha256": sha256(path)}
    doc = {
        "schema": SCHEMA,
        "platform": args.platform,
        "version": args.version,
        "source_sha": args.source_sha,
        "packages": packages,
    }
    schema(doc)
    verify_component_rpm(doc, root)
    output = root / "RELEASE-MANIFEST.json"
    write_release_json(output, doc, label="release manifest")
    return doc


def _check_requested_identity(args, doc):
    if args.platform is not None and doc["platform"] != args.platform:
        raise ValueError("Platform mismatch")
    if args.source_sha is not None and doc["source_sha"] != args.source_sha:
        raise ValueError("Source revision mismatch")
    if args.version is not None and doc["version"] != args.version:
        raise ValueError("Release version mismatch")


def verify(args):
    path = Path(args.manifest)
    if path.is_symlink() or not path.is_file():
        raise ValueError("Untrusted manifest path")
    root = path.parent.resolve(strict=True)
    with path.open(encoding="utf-8") as stream:
        doc = json.load(stream)
    schema(doc)
    _check_requested_identity(args, doc)
    for name, info in doc["packages"].items():
        path = artifact(root, info["filename"])
        if path.stat().st_size != info["size"] or sha256(path) != info["sha256"]:
            raise ValueError("Artifact failed checksum: " + name)
    verify_component_rpm(doc, root)
    return doc


def main():
    p = argparse.ArgumentParser(description=__doc__)
    commands = p.add_subparsers(dest="command", required=True)
    creation = commands.add_parser("create")
    creation.add_argument("--platform", choices=PLATFORMS, required=True)
    creation.add_argument("--version", required=True)
    creation.add_argument("--source-sha", required=True)
    creation.add_argument("--directory", required=True)
    creation.add_argument("--package", action="append", default=[])
    inspection = commands.add_parser("verify")
    inspection.add_argument("--manifest", required=True)
    inspection.add_argument("--platform", choices=PLATFORMS)
    inspection.add_argument("--source-sha")
    inspection.add_argument("--version")
    args = p.parse_args()
    try:
        result = create(args) if args.command == "create" else verify(args)
    except (ValueError, OSError, json.JSONDecodeError) as err:
        p.exit(1, "Release manifest rejected: " + str(err) + "\n")
    print("PASS: %s %s %s" % (result["platform"], result["version"], result["source_sha"]))


if __name__ == "__main__":
    main()
