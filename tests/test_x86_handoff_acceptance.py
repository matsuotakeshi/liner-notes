"""The trusted-parent handoff copies only the administrator's explicit release inputs."""

import stat
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import x86_qa_handoff as handoff


class HandoffTests(unittest.TestCase):
    def check_published_files(self, sha, root, fixture):
        with patch.object(Path, "lstat", fixture):
            handoff.collect(sha, root / "output")
        files = list((root / "output").rglob("*.json"))
        self.assertEqual(len(files), 1)
        self.assertEqual(files[0].read_text(), "sample")
        self.assertFalse((files[0].parent / "not-for-publication.txt").exists())

    def check_unsafe_metadata(self, sha, root, fixture):
        for attr, value in (
            ("st_uid", 12345),
            ("st_nlink", 2),
            ("st_mode", stat.S_IFREG | 0o666),
        ):

            def unsafe(path):
                result = fixture(path)
                if path.name == "SERVICES.json":
                    setattr(result, attr, value)
                return result

            with (
                self.subTest(attr=attr),
                patch.object(Path, "lstat", unsafe),
                self.assertRaises(ValueError),
            ):
                handoff.collect(sha, root / attr)

    def test_export_and_trust_checks(self):
        sha = "a" * 40
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "inbox" / sha / "freebsd14-i386"
            source.mkdir(parents=True)
            (source / "SERVICES.json").write_text("sample", encoding="ascii")
            (source / "not-for-publication.txt").write_text("unrelated data", encoding="ascii")
            lstat = Path.lstat

            def fixture(path):
                info = lstat(path)
                return SimpleNamespace(
                    st_mode=info.st_mode & ~0o022, st_uid=0, st_size=info.st_size, st_nlink=1
                )

            with (
                patch.object(handoff, "INBOX", root / "inbox"),
                patch.object(handoff, "LOCAL_FILES", {"freebsd14-i386": ["SERVICES.json"]}),
            ):
                self.check_published_files(sha, root, fixture)
                self.check_unsafe_metadata(sha, root, fixture)
                with self.assertRaises(ValueError):
                    handoff.collect("../bad", root / "wrong-sha")


if __name__ == "__main__":
    unittest.main()
