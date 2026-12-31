#!/usr/bin/env python3
"""Verify FreeBSD/Rocky/Debian candidates belong to one exact source revision.

This reads existing CI artifacts only. It never installs, deploys or runs the
built packages. CI run origin and signing must be authenticated separately.
"""

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
from pathlib import Path
from types import SimpleNamespace

from release_manifest import verify, write_release_json
from x86_release_notes import NOTE_PINS, verify_release_notes

PLATFORMS = ("freebsd15", "rocky10", "debian13")
APPARMOR_PLATFORM = "debian13-apparmor"
SOLARIS_PLATFORM = "solaris11.4-amd64"
SOLARIS_ARCHIVE = "liner-notes-solaris11.4-amd64.p5p"
X86_PLATFORMS = ("freebsd14-i386", "debian12-i386", "opensuse-tumbleweed-i586")
X86_IDENTITY = {
    "freebsd14-i386": ("i386", r"14\.[0-9]+-RELEASE(?:-p[0-9]+)?"),
    "debian12-i386": ("i386", r"Debian GNU/Linux 12(?: \(bookworm\))? \(12\)"),
    "opensuse-tumbleweed-i586": ("i586", r"openSUSE Tumbleweed \(20[0-9]{6}\)"),
}
X86_CHECKS = frozenset(
    (
        "elf32",
        "dependencies",
        "make-check",
        "service-lifecycle",
        "upgrade",
        "reinstall",
        "remove",
        "restore",
        "sqlite-roundtrip",
        "cross-arch-link",
    )
)
HEX_SHA = re.compile(r"[0-9a-f]{40}\Z")
CHECKSUM = re.compile(r"([0-9a-f]{64})  ((?:\./)?[A-Za-z0-9_.+~:-]+)\Z")
V077_PREVIOUS_POLICY_SHA256 = "596a869775196f65dd17e9c2506791e71db090e1a36b6e828d74aca40960a6e9"
V077_PREVIOUS_MODULE_SHA256 = "0585e1a07161c71cd9586611fa7e9f7ce3250c46c319e4cb261c01f90bee94e1"
V077_POLICY_VERSION = "0.3.1-2.el10"
SELINUX_ALLOW_CHECKS = {"bbs", "ssh", "web", "link", "transfer", "backup-restore", "door-broker"}
SELINUX_DENY_CHECKS = {"web-bbs-data", "door-bbs-data", "door-ssh-key", "ssh-exec"}


def _verify_manifest(folder, *, source_sha, platform, version):
    return verify(
        SimpleNamespace(
            manifest=str(folder / "RELEASE-MANIFEST.json"),
            source_sha=source_sha,
            platform=platform,
            version=version,
        )
    )


def check_sha256sums(root, metadata):
    expected = {entry["filename"]: entry["sha256"] for entry in metadata["packages"].values()}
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
    return values


def verify_solaris(folder, source_sha, version):
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError("Missing or unsafe Solaris IPS candidate directory")
    receipt = folder / "SOLARIS-PACKAGE.json"
    archive = folder / SOLARIS_ARCHIVE
    if any(path.is_symlink() or not path.is_file() for path in (receipt, archive)):
        raise ValueError("Missing or unsafe Solaris IPS archive or acceptance receipt")
    record = json.loads(receipt.read_text(encoding="ascii"))
    expected = {
        "source_sha": source_sha,
        "version": version,
        "archive": SOLARIS_ARCHIVE,
        "acceptance": "passed",
    }
    if not isinstance(record, dict) or any(
        record.get(key) != value for key, value in expected.items()
    ):
        raise ValueError(
            "Solaris IPS receipt does not match the release commit, version or acceptance"
        )
    with archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if archive.stat().st_size == 0 or record.get("sha256") != digest:
        raise ValueError("Solaris IPS archive SHA-256 or size mismatch")
    return {
        "source_sha": source_sha,
        "version": version,
        "acceptance": "passed",
        "packages": {"liner-notes": {"filename": SOLARIS_ARCHIVE, "sha256": digest}},
    }


def record_bytes(record):
    return (json.dumps(record, ensure_ascii=False, indent=2, sort_keys=True) + "\n").encode("utf-8")


def rpm_policy_sha256(rpm):
    """Hash the packaged module itself without installing the RPM or running scriptlets."""
    extractor = shutil.which("bsdtar") or shutil.which("tar")
    if not extractor:
        raise ValueError("Reading the SELinux RPM requires libarchive's bsdtar")
    try:
        with tempfile.TemporaryFile() as output:
            process = subprocess.run(
                [extractor, "-xOf", str(rpm), "./usr/share/selinux/packages/liner_notes.pp"],
                stdout=output,
                stderr=subprocess.PIPE,
                timeout=30,
                check=False,
            )
            if process.returncode or not output.tell():
                raise ValueError("Missing or unreadable SELinux module in the candidate RPM")
            output.seek(0)
            return hashlib.file_digest(output, "sha256").hexdigest()
    except (OSError, subprocess.TimeoutExpired) as err:
        raise ValueError("Could not inspect the SELinux RPM payload with bsdtar") from err


def selinux_receipt(folder, filename, expected):
    path = folder / filename
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 65536:
        raise ValueError("Missing or unsafe SELinux receipt: " + filename)
    raw = path.read_bytes()
    record = json.loads(raw)
    if not isinstance(record, dict) or any(
        type(record.get(key)) is not type(value) or record[key] != value
        for key, value in expected.items()
    ):
        raise ValueError("SELinux receipt differs from the required acceptance: " + filename)
    return record, hashlib.sha256(raw).hexdigest()


def _selinux_install_receipt(folder, source_sha, package, version, policy_digest):
    native, native_digest = selinux_receipt(
        folder,
        "SELINUX-ACCEPTANCE.json",
        {
            "source_sha": source_sha,
            "rocky_version": "10.2",
            "acceptance": "success",
            "baseline_policy_nevra": "selinux-policy-targeted-42.1.18-4.el10_2.4.noarch",
            "enforcing": True,
            "fresh_install": True,
            "rpm_reinstall": True,
            "rpm_removed": True,
            "host_entrypoints_preserved": True,
            "rpm_filename": package["filename"],
            "rpm_sha256": package["sha256"],
            "rpm_size": package["size"],
            "policy_version": version,
            "policy_sha256": policy_digest,
        },
    )
    for key in ("archive_sha256", "runtime_sha256"):
        if not isinstance(native.get(key), str) or not re.fullmatch(r"[0-9a-f]{64}", native[key]):
            raise ValueError("Missing native SELinux build digest: " + key)
    for key, required in (
        ("allow_checks", SELINUX_ALLOW_CHECKS),
        ("deny_checks", SELINUX_DENY_CHECKS),
    ):
        checks = native.get(key)
        if (
            not isinstance(checks, list)
            or not all(isinstance(name, str) for name in checks)
            or not required.issubset(checks)
        ):
            raise ValueError("Incomplete native SELinux acceptance: " + key)
    return native, native_digest


def _selinux_upgrade_receipt(folder, source_sha, package, version, policy_digest):
    upgrade, upgrade_digest = selinux_receipt(
        folder,
        "SELINUX-UPGRADE.json",
        {
            "source_sha": source_sha,
            "rocky_version": "10.3",
            "upgrade": True,
            "previous_tag": "v0.76.4",
            "previous_version": "0.3.1-1.el10",
            "previous_rpm_sha256": V077_PREVIOUS_POLICY_SHA256,
            "previous_policy_sha256": V077_PREVIOUS_MODULE_SHA256,
            "candidate_version": version,
            "candidate_rpm_sha256": package["sha256"],
            "candidate_policy_sha256": policy_digest,
        },
    )
    nevra = upgrade.get("base_policy_nevra")
    base_policy = r"selinux-policy-targeted-[0-9][\w.+~]*-[0-9][\w.+~]*\.el10(?:_[0-9]+(?:\.[0-9]+)*)?\.noarch"
    if not isinstance(nevra, str) or not re.fullmatch(base_policy, nevra, re.ASCII):
        raise ValueError("Invalid Rocky 10.3 SELinux upgrade base policy identification")
    return upgrade, upgrade_digest


def verify_v077_selinux(folder, source_sha, metadata):
    if metadata["version"] != V077_POLICY_VERSION:
        raise ValueError("Unexpected SELinux candidate policy version for v0.77/v0.78")
    package = metadata["packages"]["liner-notes-selinux"]
    policy_digest = rpm_policy_sha256(folder / package["filename"])
    native, native_digest = _selinux_install_receipt(
        folder, source_sha, package, metadata["version"], policy_digest
    )
    upgrade, upgrade_digest = _selinux_upgrade_receipt(
        folder, source_sha, package, metadata["version"], policy_digest
    )
    return {
        "policy_sha256": policy_digest,
        "native": native,
        "native_receipt_sha256": native_digest,
        "upgrade": upgrade,
        "upgrade_receipt_sha256": upgrade_digest,
    }


def _expected_x86_build(platform, source_sha, metadata):
    architecture, os_version = X86_IDENTITY[platform]
    expected = {
        "source_sha": source_sha,
        "platform": platform,
        "version": metadata["version"],
        "architecture": architecture,
        "packages": {k: v["sha256"] for k, v in metadata["packages"].items()},
    }
    return expected, os_version


def _verify_x86_service(folder, platform, source_sha, metadata, evidence, notes):
    from x86_ports_acceptance import verify_ports_dependencies
    from x86_service_acceptance import collect_acceptance

    if evidence is None or notes is None:
        raise ValueError(
            "This version requires the original service evidence and public release notes"
        )
    service_folder = evidence / platform
    if service_folder.is_symlink() or not service_folder.is_dir():
        raise ValueError("Missing or unsafe service evidence: " + platform)
    record = collect_acceptance(service_folder, folder, platform, source_sha, metadata)
    expected, os_version = _expected_x86_build(platform, source_sha, metadata)
    checks = dict.fromkeys(X86_CHECKS, "passed")
    if platform == "opensuse-tumbleweed-i586":
        checks["upgrade"] = "unverified"
    if (
        any(record.get(k) != v for k, v in expected.items())
        or not re.fullmatch(os_version, record.get("os_version", ""))
        or record.get("checks") != checks
    ):
        raise ValueError(
            "Service acceptance differs from the candidate or its required checks: " + platform
        )
    scope = {
        "freebsd14-i386": "link-with-tested-ports",
        "debian12-i386": "bookworm-standard-services",
        "opensuse-tumbleweed-i586": "fresh-install-only",
    }[platform]
    if platform == "freebsd14-i386":
        pkg = metadata["packages"]["liner-notes"]
        record["link_dependencies"] = verify_ports_dependencies(
            service_folder, source_sha, pkg["sha256"], bbs_pkg_path=folder / pkg["filename"]
        )
    record["release_scope"] = scope
    record["release_notes"] = notes
    return {
        **expected,
        "packages": metadata["packages"],
        "acceptance": scope,
        "os_version": record["os_version"],
        "acceptance_record": record,
        "receipt": {
            "path": f"x86-acceptance/{platform}/X86-ACCEPTANCE.json",
            "sha256": hashlib.sha256(record_bytes(record)).hexdigest(),
        },
    }


def _verify_x86_receipt(folder, platform, source_sha, metadata):
    receipt = folder / "X86-ACCEPTANCE.json"
    if receipt.is_symlink() or not receipt.is_file():
        raise ValueError("Missing or unsafe 32-bit acceptance receipt: " + platform)
    record = json.loads(receipt.read_text(encoding="utf-8"))
    expected, os_version = _expected_x86_build(platform, source_sha, metadata)
    expected = {"schema": 1, **expected}
    if (
        not isinstance(record, dict)
        or any(record.get(k) != v for k, v in expected.items())
        or not isinstance(record.get("os_version"), str)
        or not re.fullmatch(os_version, record["os_version"])
        or record.get("checks") != dict.fromkeys(X86_CHECKS, "passed")
    ):
        raise ValueError("32-bit acceptance is incomplete or differs from candidate: " + platform)
    return {
        "source_sha": source_sha,
        "version": metadata["version"],
        "packages": metadata["packages"],
        "acceptance": "passed",
        "architecture": expected["architecture"],
        "os_version": record["os_version"],
    }


def matches_x86_build(build, platform, architecture, version):
    """Check the package identity after check_build_info has verified the source SHA."""
    actual = build.get("platform"), build.get("architecture"), build.get("version")
    return actual == (platform, architecture, version)


def verify_x86(folder, platform, source_sha, version, evidence=None, notes=None):
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError("Missing or unsafe 32-bit candidate: " + platform)
    metadata = _verify_manifest(folder, source_sha=source_sha, platform=platform, version=None)
    if metadata["version"].split("-", 1)[0] != version:
        raise ValueError("32-bit candidate version differs from release set: " + platform)
    check_sha256sums(folder, metadata)
    architecture, _ = X86_IDENTITY[platform]
    build = check_build_info(folder, source_sha)
    if not matches_x86_build(build, platform, architecture, metadata["version"]):
        raise ValueError("32-bit build provenance differs from candidate: " + platform)
    if version in NOTE_PINS:
        return _verify_x86_service(folder, platform, source_sha, metadata, evidence, notes)
    return _verify_x86_receipt(folder, platform, source_sha, metadata)


def _check_reuse_reference(record, platform):
    if (
        record.get("platform") != platform
        or not isinstance(record.get("source_sha"), str)
        or not HEX_SHA.fullmatch(record["source_sha"])
        or any(
            type(record.get(key)) is not int or record[key] <= 0
            for key in ("run_id", "run_attempt", "artifact_id")
        )
        or not isinstance(record.get("artifact_digest"), str)
        or not re.fullmatch(r"sha256:[0-9a-f]{64}", record["artifact_digest"])
        or not isinstance(record.get("input_sha256"), str)
        or not re.fullmatch(r"[0-9a-f]{64}", record["input_sha256"])
    ):
        raise ValueError("Invalid reuse reference for " + platform)


def verify_reuse(folder, platform, source_sha):
    """Reconcile the two verified artifact records with original build inputs."""

    def read(name):
        path = folder / name
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"Missing or unsafe reuse evidence: {name}")
        data = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(data, dict):
            raise ValueError(f"Invalid reuse evidence: {name}")
        return data

    origin = read("VERIFIED-ORIGIN.json")
    evaluation = read("REUSE-EVALUATION.json")
    inputs = read("BUILD-INPUTS.json")
    for record in (origin, evaluation):
        _check_reuse_reference(record, platform)
    if (
        origin["source_sha"] == source_sha
        or evaluation["source_sha"] != source_sha
        or origin["run_id"] == evaluation["run_id"]
        or origin["artifact_id"] == evaluation["artifact_id"]
        or origin["input_sha256"] != evaluation["input_sha256"]
        or type(inputs.get("run_attempt")) is not int
        or type(inputs.get("schema")) is not int
        or inputs
        != dict(
            schema=1,
            platform=platform,
            source_sha=origin["source_sha"],
            run_attempt=origin["run_attempt"],
            input_sha256=origin["input_sha256"],
        )
    ):
        raise ValueError("Inconsistent reuse evidence for " + platform)
    return origin, evaluation


def _base_platform_source(folder, platform, source_sha, incremental):
    """Return the build SHA and the two reuse records, if present."""
    origin = folder / "VERIFIED-ORIGIN.json"
    marker = folder / "REUSE-EVALUATION.json"
    if origin.exists() or origin.is_symlink() or marker.exists() or marker.is_symlink():
        if not incremental or origin.is_symlink() or platform == "freebsd15":
            raise ValueError("Unexpected reuse reference for " + platform)
        reference, evaluation = verify_reuse(folder, platform, source_sha)
        return reference["source_sha"], reference, evaluation
    return source_sha, None, None


def _verify_base_platforms(base, source_sha, incremental):
    versions = set()
    summary = {"schema": 1, "source_sha": source_sha, "platforms": {}}
    if incremental:
        summary["kind"] = "incremental-candidates"
    for platform in PLATFORMS:
        folder = base / platform
        if folder.is_symlink() or not folder.is_dir():
            raise ValueError("Missing/unsafe candidate platform: " + platform)
        platform_sha, reference, evaluation = _base_platform_source(
            folder, platform, source_sha, incremental
        )
        metadata = _verify_manifest(
            folder, source_sha=platform_sha, platform=platform, version=None
        )
        versions.add(metadata["version"].split("-", 1)[0])
        check_sha256sums(folder, metadata)
        check_build_info(folder, platform_sha)
        summary["platforms"][platform] = {
            "version": metadata["version"],
            "packages": {
                name: {"sha256": data["sha256"], "filename": data["filename"]}
                for name, data in metadata["packages"].items()
            },
        }
        if incremental:
            summary["platforms"][platform].update(
                source_sha=platform_sha, reused=reference is not None
            )
            if reference:
                summary["platforms"][platform].update(origin=reference, evaluation=evaluation)
    if incremental and not any(row["reused"] for row in summary["platforms"].values()):
        raise ValueError("An incremental candidate set must contain verified reuse")
    if len(versions) != 1:
        raise ValueError("Incompatible base versions across OS packages")
    summary["version"] = versions.pop()
    return summary


def _verify_and_add_selinux(base, source_sha, summary, require_selinux):
    component = base / "rocky10-selinux"
    if component.exists() or component.is_symlink():
        if component.is_symlink() or not component.is_dir():
            raise ValueError("Unsafe SELinux candidate component")
        metadata = _verify_manifest(
            component, source_sha=source_sha, platform="rocky10-selinux", version=None
        )
        check_sha256sums(component, metadata)
        check_build_info(component, source_sha)
        summary["components"]["rocky10-selinux"] = {
            "source_sha": source_sha,
            "version": metadata["version"],
            "packages": metadata["packages"],
        }
        if summary["version"] in ("0.77", "0.78"):
            acceptance = verify_v077_selinux(component, source_sha, metadata)
            summary["components"]["rocky10-selinux"]["acceptance"] = acceptance
    elif require_selinux:
        raise ValueError("Required SELinux candidate component was not generated")


def _verify_and_add_apparmor(base, source_sha, summary, require_apparmor):
    apparmor = base / APPARMOR_PLATFORM
    if require_apparmor or apparmor.exists() or apparmor.is_symlink():
        if apparmor.is_symlink() or not apparmor.is_dir():
            raise ValueError("Missing or unsafe AppArmor candidate component")
        version = summary["platforms"]["debian13"]["version"]
        metadata = _verify_manifest(
            apparmor, source_sha=source_sha, platform=APPARMOR_PLATFORM, version=version
        )
        check_sha256sums(apparmor, metadata)
        check_build_info(apparmor, source_sha)
        summary["components"][APPARMOR_PLATFORM] = {
            "source_sha": source_sha,
            "version": version,
            "packages": metadata["packages"],
        }


def _verify_and_add_x86(base, source_sha, summary, require_x86, x86_evidence):
    if x86_evidence is not None and (not require_x86 or summary["version"] not in NOTE_PINS):
        raise ValueError("Supplementary evidence requires a conditional 32-bit release set")
    if require_x86:
        notes = None
        if summary["version"] in NOTE_PINS:
            if x86_evidence is None:
                raise ValueError("This version requires original 32-bit service evidence")
            x86_evidence = Path(x86_evidence)
            if x86_evidence.is_symlink() or not x86_evidence.is_dir():
                raise ValueError("Invalid 32-bit evidence root")
            notes = verify_release_notes(
                base / NOTE_PINS[summary["version"]][0], summary["version"]
            )
            summary["release_notes"] = notes
        for platform in X86_PLATFORMS:
            summary["components"][platform] = verify_x86(
                base / platform, platform, source_sha, summary["version"], x86_evidence, notes
            )


def verify_set(
    root,
    source_sha,
    require_selinux=False,
    *,
    require_solaris=False,
    require_apparmor=False,
    require_x86=False,
    x86_evidence=None,
    incremental=False,
):
    if not HEX_SHA.fullmatch(source_sha):
        raise ValueError("A complete lowercase source SHA is required")
    base = Path(root).resolve(strict=True)
    if not base.is_dir():
        raise ValueError("Release set root must be a directory")
    if incremental and (require_apparmor or require_solaris or require_x86):
        raise ValueError("Release-only components require an exact source revision")
    summary = _verify_base_platforms(base, source_sha, incremental)
    summary["components"] = {}
    _verify_and_add_selinux(base, source_sha, summary, require_selinux)
    _verify_and_add_apparmor(base, source_sha, summary, require_apparmor)
    solaris = base / SOLARIS_PLATFORM
    if require_solaris or solaris.exists() or solaris.is_symlink():
        summary["components"][SOLARIS_PLATFORM] = verify_solaris(
            solaris, source_sha, summary["version"]
        )
    _verify_and_add_x86(base, source_sha, summary, require_x86, x86_evidence)
    return summary


def write_x86_records(destination, result):
    dest = Path(destination)
    if dest.exists() or dest.is_symlink():
        raise ValueError("Refusing to overwrite acceptance records")
    staging = Path(tempfile.mkdtemp(prefix=".x86-receipts-", dir=dest.parent))
    try:
        for platform in X86_PLATFORMS:
            component = result["components"][platform]
            folder = staging / platform
            folder.mkdir()
            (folder / "X86-ACCEPTANCE.json").write_bytes(
                record_bytes(component["acceptance_record"])
            )
        staging.rename(dest)
    finally:
        if staging.exists():
            shutil.rmtree(staging)


def _parser():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True)
    p.add_argument("--source-sha", required=True)
    p.add_argument("--output")
    p.add_argument(
        "--incremental",
        action="store_true",
        help="Assemble an ordinary candidate set with verified original revisions",
    )
    p.add_argument(
        "--require-selinux",
        action="store_true",
        help="Reject a release set without its exact-SHA optional policy RPM",
    )
    p.add_argument(
        "--require-solaris",
        action="store_true",
        help="Require an accepted, exact-version Solaris IPS archive",
    )
    p.add_argument(
        "--require-apparmor",
        action="store_true",
        help="Require the optional AppArmor DEB matching the Debian candidate",
    )
    p.add_argument(
        "--require-x86",
        action="store_true",
        help="Include all three exact-SHA 32-bit candidates with complete acceptance",
    )
    p.add_argument(
        "--x86-evidence", type=Path, help="Authenticated supporting evidence for v0.77/v0.78"
    )
    p.add_argument(
        "--x86-records", type=Path, help="New output directory for the three verified receipts"
    )
    return p


def _print_summary(result):
    print(
        "PASS: checked all three OS candidate manifests for "
        + result["source_sha"]
        + " version "
        + result["version"]
    )
    print(
        "SELinux component: "
        + (
            "verified " + result["components"]["rocky10-selinux"]["version"]
            if "rocky10-selinux" in result["components"]
            else "not included; no policy RPM verified"
        )
    )
    if SOLARIS_PLATFORM in result["components"]:
        print("Solaris component: verified " + result["components"][SOLARIS_PLATFORM]["version"])


def main():
    p = _parser()
    args = p.parse_args()
    if args.x86_records and not args.x86_evidence:
        p.error("--x86-records requires --x86-evidence")
    try:
        result = verify_set(
            args.root,
            args.source_sha,
            args.require_selinux,
            require_solaris=args.require_solaris,
            require_apparmor=args.require_apparmor,
            require_x86=args.require_x86,
            x86_evidence=args.x86_evidence,
            incremental=args.incremental,
        )
        if args.x86_records:
            write_x86_records(args.x86_records, result)
        if args.output:
            write_release_json(Path(args.output), result, label="release set receipt")
        _print_summary(result)
    except (OSError, ValueError, UnicodeError, json.JSONDecodeError) as err:
        p.exit(1, "Release set rejected: " + str(err) + "\n")


if __name__ == "__main__":
    main()
