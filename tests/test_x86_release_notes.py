"""Conditional release notes must be the complete published document."""

import hashlib
import tempfile
import unittest
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from x86_release_notes import RELEASE_NOTES_FILENAME, verify_release_notes


OFFICIAL = ROOT / "docs" / "development" / "release-ci" / RELEASE_NOTES_FILENAME


class ReleaseNotesTests(unittest.TestCase):
    def test_published_document_and_its_attached_copy(self):
        data = OFFICIAL.read_bytes()
        text = data.decode("utf-8")
        for phrase in (
            "v0.77の配布対象は新規導入です。",
            "openSUSE Tumbleweed i586での旧版v0.76.4からv0.77への更新は未検証です。",
            "security/openssl | 3.5.10_1,1",
            "lang/python312 | 3.12.16_1",
            "security/py-cryptography | 50.0.2_1,1",
            "base OpenSSL 3.0.22",
            "AppArmor 4.0以上",
            "Debian 12 i386での追加ポリシーのEnforce動作は未検証です。",
        ):
            self.assertIn(phrase, text)
        self.assertNotIn("<!--", text)
        expected = {
            "filename": OFFICIAL.name,
            "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
            "version": "0.77",
            "opensuse_upgrade_from_0_76_4": "not-tested",
        }
        self.assertEqual(verify_release_notes(OFFICIAL, "0.77"), expected)
        with tempfile.TemporaryDirectory() as tmp:
            copy = Path(tmp) / OFFICIAL.name
            copy.write_bytes(data)
            self.assertEqual(verify_release_notes(copy, "0.77"), expected)

    def test_edited_hidden_stale_or_contradictory_text_is_rejected(self):
        original = OFFICIAL.read_text(encoding="utf-8")
        cases = {
            "changes meaning with same byte length": original.replace(
                "更新は未検証", "更新は検証済"
            ),
            "hidden": "<!--\n" + original + "-->\n",
            "contradictory": original + "\n旧版からの更新も検証済みです。\n",
            "old version": original.replace("v0.77", "v0.76"),
            "missing condition": original.replace("AppArmor 4.0以上", "AppArmor"),
            "source excerpt": original.split("## openSUSE")[1],
        }
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / OFFICIAL.name
            for reason, text in cases.items():
                with self.subTest(reason=reason):
                    path.write_bytes(text.encode("utf-8"))
                    with self.assertRaisesRegex(ValueError, "differ"):
                        verify_release_notes(path, "0.77")
            path.write_bytes(b"\xff\xfe" + original.encode("utf-16-le"))
            with self.assertRaisesRegex(ValueError, "differ"):
                verify_release_notes(path, "0.77")

    def test_v078_notes_are_pinned_separately(self):
        candidate = OFFICIAL.with_name("RELEASE-NOTES-v0.78-x86.md")
        self.assertEqual(verify_release_notes(candidate, "0.78")["version"], "0.78")
        with self.assertRaises(ValueError):
            verify_release_notes(candidate, "0.77")
        with tempfile.TemporaryDirectory() as tmp:
            copy = Path(tmp) / candidate.name
            copy.write_bytes(OFFICIAL.read_bytes())
            with self.assertRaisesRegex(ValueError, "differ"):
                verify_release_notes(copy, "0.78")

    def test_wrong_version_name_or_missing_attachment(self):
        for version in ("0.76.4", "0.77.1", "0.79"):
            with self.subTest(version=version), self.assertRaisesRegex(ValueError, "version"):
                verify_release_notes(OFFICIAL, version)
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(ValueError):
                verify_release_notes(OFFICIAL, "0.78")
            wrong = Path(tmp) / "RELEASE-NOTES-v0.76-x86.md"
            wrong.write_bytes(OFFICIAL.read_bytes())
            for invalid in (wrong, Path(tmp) / OFFICIAL.name, Path(tmp)):
                with self.subTest(path=invalid), self.assertRaisesRegex(ValueError, "invalid"):
                    verify_release_notes(invalid, "0.77")

    def test_symlink_to_official_file_is_not_a_release_asset(self):
        with tempfile.TemporaryDirectory() as tmp:
            link = Path(tmp) / OFFICIAL.name
            try:
                link.symlink_to(OFFICIAL)
            except (OSError, NotImplementedError) as error:
                self.skipTest(f"symlinks unavailable: {error}")
            with self.assertRaisesRegex(ValueError, "invalid"):
                verify_release_notes(link, "0.77")


if __name__ == "__main__":
    unittest.main()
