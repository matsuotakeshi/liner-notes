"""The stopped station must remain unchanged, including SQLite WAL sidecars."""

from contextlib import closing
import gzip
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


class RestorePublication(unittest.TestCase):
    """An extracted station is not ready until its database has been published."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        source = self.root / "station"
        source.mkdir()
        self.streams = {"notes": b"RTBOARD4", "members": b"RTMEMB01"}
        for name, content in self.streams.items():
            (source / name).write_bytes(content)
        self.archive = self.root / "backup.tgz"
        tools.maintenance.backup(source, "notes", "members", self.archive)
        self.original = self.archive.read_bytes()
        self.output = self.root / "restore"

    def check_incomplete(self, *, database_exists):
        marker = self.output / tools.maintenance.INCOMPLETE
        self.assertIn("do not start", marker.read_text())
        self.assertEqual((self.output / "liner.sqlite").exists(), database_exists)
        self.assertFalse(list(self.output.glob(".db-import-*")))
        with self.assertRaisesRegex(ValueError, "incomplete maintenance"):
            tools.maintenance.inventory(self.output)
        with self.assertRaisesRegex(ValueError, "output must not exist"):
            tools.restore(self.archive, self.output)
        self.assertTrue(marker.is_file())
        self.assertEqual(self.archive.read_bytes(), self.original)

    def test_truncated_gzip_footer_does_not_reserve_output(self):
        partial = self.root / "truncated.tgz"
        partial.write_bytes(self.original[:-1])
        with self.assertRaises((EOFError, gzip.BadGzipFile)):
            tools.restore(partial, self.output)
        self.assertFalse(self.output.exists())
        self.assertEqual(partial.read_bytes(), self.original[:-1])

    def test_repacked_archive_during_extraction_stops_before_import(self):
        # Identical TAR payload and manifest, but not the verified archive bytes.
        repacked = self.root / "repacked.tgz"
        repacked.write_bytes(gzip.compress(gzip.decompress(self.original), mtime=1))
        inspect = tools.maintenance.inspect_archive
        before, after = inspect(self.archive), inspect(repacked)
        self.assertNotEqual(before.pop("archive_sha256"), after.pop("archive_sha256"))
        self.assertEqual(before, after)

        def swap_on_extract(path, output=None):
            return inspect(path if output is None else repacked, output)

        with (
            patch.object(tools.maintenance, "inspect_archive", side_effect=swap_on_extract),
            patch.object(tools, "import_copy") as convert,
            self.assertRaisesRegex(ValueError, "Backup changed during restore"),
        ):
            tools.restore(self.archive, self.output)
        convert.assert_not_called()
        self.check_incomplete(database_exists=False)
        self.check_fresh_restore()

    def test_competing_database_is_not_replaced(self):
        final = self.output / "liner.sqlite"
        convert = tools._import_copy

        def reserve_after_verification(*args, **kwargs):
            result = convert(*args, **kwargs)
            with final.open("xb") as other:
                other.write(b"other owner")
            return result

        with patch.object(tools, "_import_copy", side_effect=reserve_after_verification):
            with self.assertRaises(FileExistsError):
                tools.restore(self.archive, self.output)
        self.check_incomplete(database_exists=True)
        self.check_fresh_restore()
        self.assertEqual(final.read_bytes(), b"other owner")

    def test_failed_stream_check_leaves_no_published_database(self):
        with patch.object(tools, "_verify_import_streams", side_effect=ValueError("stream error")):
            with self.assertRaisesRegex(ValueError, "stream error"):
                tools.restore(self.archive, self.output)
        self.check_incomplete(database_exists=False)

    def test_directory_sync_failure_after_publication_requires_fresh_restore(self):
        sync = tools.maintenance.sync_directory

        def fail_after_link(path):
            if (self.output / "liner.sqlite").exists():
                raise OSError("directory sync failure")
            sync(path)

        with patch.object(tools.maintenance, "sync_directory", side_effect=fail_after_link):
            with self.assertRaisesRegex(OSError, "directory sync failure"):
                tools.restore(self.archive, self.output)
        self.check_incomplete(database_exists=True)
        self.check_fresh_restore()

    def check_fresh_restore(self):
        retry = self.root / "retry"
        result = tools.restore(self.archive, retry)
        self.assertEqual(result["database"]["streams"], 2)
        self.assertFalse((retry / tools.maintenance.INCOMPLETE).exists())
        self.assertTrue((self.output / tools.maintenance.INCOMPLETE).exists())
        with closing(sqlite3.connect(retry / "liner.sqlite")) as db:
            rows = db.execute(
                "SELECT name, substr(value, 1, length) FROM streams JOIN blocks ON id=stream"
            )
            self.assertEqual(dict(rows), self.streams)
            self.assertEqual(db.execute("PRAGMA integrity_check").fetchall(), [("ok",)])
        self.assertEqual(self.archive.read_bytes(), self.original)


if __name__ == "__main__":
    unittest.main()
