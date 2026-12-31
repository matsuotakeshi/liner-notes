"""Build the public companion ZIP from an already verified release set."""

import argparse
import hashlib
import json
import tempfile
import zipfile
from pathlib import Path

from x86_ports_acceptance import PLATFORM, PORTS, release_filename
from x86_release_notes import NOTE_PINS, verify_release_notes
from verify_release_set import X86_PLATFORMS


def _condition_files(summary, source_sha, evidence, notes, receipts):
    if summary.get("version") not in NOTE_PINS or summary.get("source_sha") != source_sha:
        raise ValueError("Wrong release set")
    public_notes = verify_release_notes(notes, summary["version"])
    if summary.get("release_notes") != public_notes:
        raise ValueError("Release notes differ from verified manifest")
    files = {public_notes["filename"]: (notes, public_notes["sha256"])}
    for platform in X86_PLATFORMS:
        row = summary["components"][platform]
        path = f"x86-acceptance/{platform}/X86-ACCEPTANCE.json"
        if row["source_sha"] != source_sha or row["receipt"]["path"] != path:
            raise ValueError("Unexpected receipt source or filename")
        files[path] = (receipts / platform / "X86-ACCEPTANCE.json", row["receipt"]["sha256"])
    deps = summary["components"][PLATFORM]["acceptance_record"]["link_dependencies"]["packages"]
    if set(deps) != set(PORTS):
        raise ValueError("Unexpected Ports package inventory")
    for name, item in deps.items():
        path = f"{PLATFORM}/ports-packages/{release_filename(name)}"
        if item["binary_path"] != path or (evidence / path).stat().st_size != item["size"]:
            raise ValueError("Unexpected Ports package path or size")
        files[path] = (evidence / path, item["sha256"])
    return files


def _write_archive(archive, files, sums):
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as z:
        for name, (source, _) in sorted(files.items()):
            if source.is_symlink() or not source.is_file():
                raise ValueError("Missing or unsafe public file: " + name)
            z.write(source, name)
        z.writestr("SHA256SUMS", sums)


def _verify_archive(archive, files, sums):
    with zipfile.ZipFile(archive) as z:
        for name, (_, expected) in files.items():
            with z.open(name) as member:
                if hashlib.file_digest(member, "sha256").hexdigest() != expected:
                    raise ValueError("Public archive checksum mismatch: " + name)
        if z.read("SHA256SUMS") != sums:
            raise ValueError("Public archive checksum list differs")


def build_conditions(summary, source_sha, evidence, notes, receipts, output):
    files = _condition_files(summary, source_sha, evidence, notes, receipts)
    sums = "".join(f"{digest}  {name}\n" for name, (_, digest) in sorted(files.items())).encode(
        "ascii"
    )
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        archive = Path(tmp) / "bundle.zip"
        _write_archive(archive, files, sums)
        # Verify the bytes inside the archive that the operator will actually attach.
        _verify_archive(archive, files, sums)
        if output.is_symlink() or output.exists():
            raise ValueError("Refusing to replace the public archive")
        archive.rename(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release-set", required=True, type=Path)
    parser.add_argument("--source-sha", required=True)
    parser.add_argument("--evidence", required=True, type=Path)
    parser.add_argument("--notes", required=True, type=Path)
    parser.add_argument("--receipts", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    build_conditions(
        json.loads(args.release_set.read_text(encoding="utf-8")),
        args.source_sha,
        args.evidence,
        args.notes,
        args.receipts,
        args.output,
    )
