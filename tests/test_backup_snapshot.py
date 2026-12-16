"""The stopped station must remain unchanged, including SQLite WAL sidecars."""

from contextlib import closing
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import database_tools as tools


class BackupSnapshot(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.source = self.root / "station"
        self.source.mkdir()
        self.db = self.source / "liner.sqlite"
        self.out = self.root / "export"
        (self.source / "liner.sqlite.lock").touch()
        with closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("PRAGMA journal_mode=WAL").fetchone(), ("wal",))
            db.executescript("""
                CREATE TABLE storage_meta(id INTEGER PRIMARY KEY, version INTEGER);
                INSERT INTO storage_meta VALUES(1,1);
                CREATE TABLE streams(id INTEGER, name TEXT, length INTEGER);
                CREATE TABLE ui_preferences(user INTEGER PRIMARY KEY, profile TEXT);
                INSERT INTO ui_preferences VALUES(1,'rtbbs');
            """)

    def files(self):
        return {p.name: p.read_bytes() for p in self.source.iterdir()}

    def check_export(self, profile):
        before = self.files()
        tools.export_instance(self.source, self.db, "notes", self.out)
        self.assertEqual(self.files(), before)
        self.assertFalse(list(self.root.glob(".liner-db-read-*")))
        with closing(sqlite3.connect(self.out / "notes.features.sqlite")) as db:
            self.assertEqual(db.execute("SELECT * FROM ui_preferences").fetchall(), [(1, profile)])

    def test_clean_wal_database(self):
        self.assertFalse(Path(str(self.db) + "-wal").exists())
        self.check_export("rtbbs")

    def test_committed_wal_without_shared_memory(self):
        # Stop after COMMIT without a checkpoint. No process holds the file.
        subprocess.run(
            [
                sys.executable,
                "-c",
                """
import os, sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.execute("UPDATE ui_preferences SET profile='mmm'")
db.commit()
os._exit(0)
""",
                str(self.db),
            ],
            check=True,
            timeout=20,
        )
        self.assertGreater(Path(str(self.db) + "-wal").stat().st_size, 0)
        Path(str(self.db) + "-shm").unlink(missing_ok=True)
        self.check_export("mmm")

    def test_reject_sidecar_link(self):
        unrelated = self.root / "unrelated"
        unrelated.write_bytes(b"fixture")
        Path(str(self.db) + "-wal").symlink_to(unrelated)
        with self.assertRaises(ValueError):
            tools.export_instance(self.source, self.db, "notes", self.out)
        self.assertFalse(self.out.exists())
        self.assertEqual(unrelated.read_bytes(), b"fixture")

    def test_write_failure_removes_snapshot_and_releases_lock(self):
        before = self.files()
        with patch.object(
            tools.shutil, "copyfileobj", side_effect=OSError("fixture write failure")
        ):
            with self.assertRaises(OSError):
                tools.export_instance(self.source, self.db, "notes", self.out)
        self.assertFalse(self.out.exists())
        self.assertEqual(self.files(), before)
        self.check_export("rtbbs")


if __name__ == "__main__":
    unittest.main()
