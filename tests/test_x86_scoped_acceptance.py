"""Integration of the v0.77 per-platform gates and the emitted public receipts."""

import hashlib
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import verify_release_set as gate
from x86_release_conditions import build_conditions
from x86_ports_acceptance import PLATFORM, PORTS, release_filename
from x86_release_notes import RELEASE_NOTES_FILENAME, verify_release_notes

SOURCE = "a" * 40


class ScopedAcceptance(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        doc = (
            Path(__file__).resolve().parents[1]
            / "docs/development/release-ci"
            / RELEASE_NOTES_FILENAME
        )
        self.notes_path = doc
        self.notes = verify_release_notes(doc, "0.77")

    def candidate(self, platform, checks=None):
        evidence = self.root / "evidence"
        folder = self.root / "candidates" / platform
        folder.mkdir(parents=True, exist_ok=True)
        (evidence / platform).mkdir(parents=True, exist_ok=True)
        arch = gate.X86_IDENTITY[platform][0]
        os_version = {
            "freebsd14-i386": "14.5-RELEASE-p5",
            "debian12-i386": "Debian GNU/Linux 12 (12)",
            "opensuse-tumbleweed-i586": "openSUSE Tumbleweed (20261203)",
        }[platform]
        metadata = {
            "packages": {"liner-notes": {"filename": "sample", "sha256": "d" * 64}},
            "version": "0.77",
        }
        actual = {
            "source_sha": SOURCE,
            "platform": platform,
            "version": "0.77",
            "architecture": arch,
            "packages": {"liner-notes": "d" * 64},
            "os_version": os_version,
            "checks": dict.fromkeys(gate.X86_CHECKS, "passed"),
        }
        if platform == "opensuse-tumbleweed-i586":
            actual["checks"]["upgrade"] = "unverified"
        if checks:
            actual["checks"].update(checks)
        build = {"architecture": arch, "platform": platform, "version": "0.77"}
        with (
            patch.object(gate, "verify", return_value=metadata),
            patch.object(gate, "check_sha256sums"),
            patch.object(gate, "check_build_info", return_value=build),
            patch("x86_service_acceptance.collect_acceptance", return_value=actual),
            patch(
                "x86_ports_acceptance.verify_ports_dependencies",
                return_value={"profile": "checked"},
            ) as ports,
        ):
            result = gate.verify_x86(folder, platform, SOURCE, "0.77", evidence, self.notes)
            self.assertEqual(ports.call_count, int(platform == "freebsd14-i386"))
            return result

    def test_output_hashes_and_scopes(self):
        components = {p: self.candidate(p) for p in gate.X86_PLATFORMS}
        dest = self.root / "x86-acceptance"
        gate.write_x86_records(dest, {"components": components})
        for platform, item in components.items():
            data = (self.root / item["receipt"]["path"]).read_bytes()
            self.assertEqual(item["receipt"]["sha256"], hashlib.sha256(data).hexdigest())
            self.assertEqual(json.loads(data)["release_notes"], self.notes)
        self.assertEqual(components["opensuse-tumbleweed-i586"]["acceptance"], "fresh-install-only")
        with self.assertRaises(ValueError):
            gate.write_x86_records(dest, {"components": components})

    def test_public_zip_paths_and_tampering(self):
        components = {p: self.candidate(p) for p in gate.X86_PLATFORMS}
        dest = self.root / "x86-acceptance"
        evidence = self.root / "evidence"
        pkgdir = evidence / PLATFORM / "ports-packages"
        pkgdir.mkdir()
        packages = {}
        for name in PORTS:
            path = pkgdir / release_filename(name)
            path.write_bytes(name.encode("ascii"))
            packages[name] = {
                "binary_path": path.relative_to(evidence).as_posix(),
                "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                "size": path.stat().st_size,
            }
        freebsd = components[PLATFORM]
        freebsd["acceptance_record"]["link_dependencies"] = {"packages": packages}
        freebsd["receipt"]["sha256"] = hashlib.sha256(
            gate.record_bytes(freebsd["acceptance_record"])
        ).hexdigest()
        summary = {
            "components": components,
            "version": "0.77",
            "source_sha": SOURCE,
            "release_notes": self.notes,
        }
        gate.write_x86_records(dest, summary)
        output = self.root / "public.zip"
        build_conditions(summary, SOURCE, evidence, self.notes_path, dest, output)
        with zipfile.ZipFile(output) as archive:
            self.assertEqual(len(archive.namelist()), 8)
            self.assertEqual(archive.read(RELEASE_NOTES_FILENAME), self.notes_path.read_bytes())
        receipt = dest / "debian12-i386/X86-ACCEPTANCE.json"
        receipt.write_bytes(b"changed after acceptance")
        rejected = self.root / "rejected.zip"
        with self.assertRaisesRegex(ValueError, "checksum mismatch"):
            build_conditions(summary, SOURCE, evidence, self.notes_path, dest, rejected)
        self.assertFalse(rejected.exists())

    def test_only_opensuse_upgrade_may_be_unverified(self):
        for p, check in [
            ("debian12-i386", "upgrade"),
            ("freebsd14-i386", "upgrade"),
            ("opensuse-tumbleweed-i586", "restore"),
        ]:
            with (
                self.subTest(p=p, check=check),
                self.assertRaisesRegex(ValueError, "required checks"),
            ):
                self.candidate(p, {check: "unverified"})


if __name__ == "__main__":
    unittest.main()
