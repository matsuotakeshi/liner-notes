#!/usr/bin/env python3
"""Offline SQLite restore checks must not create locks/SHM on original data."""

import hashlib
import contextlib
import os
from pathlib import Path
import shutil
import sqlite3
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import deploy_restore as restore


class ReadOnlyRestoreTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='deploy-readonly-')
        self.root = Path(self.temporary.name)
        self.source = self.root / 'source'
        self.source.mkdir()
        self.database = self.source / 'database.sqlite'

    def tearDown(self):
        self.temporary.cleanup()

    def create(self, wal=False):
        # Abrupt process exit keeps committed WAL frames without checkpointing.
        code = (
            "import os,sqlite3,sys;d=sqlite3.connect(sys.argv[1]);"
            + ("d.execute('PRAGMA journal_mode=WAL');" if wal else '')
            + "d.execute('CREATE TABLE records(n INTEGER,body TEXT)');"
            "d.execute(\"INSERT INTO records VALUES (7,'committed WAL content')\");"
            "d.commit();os._exit(0)"
        )
        subprocess.run([sys.executable, '-c', code, str(self.database)], check=True)
        if wal:
            Path(str(self.database) + '-shm').unlink()

    def state(self):
        return {
            path.name: (
                hashlib.sha256(path.read_bytes()).hexdigest(),
                stat.S_IMODE(path.stat().st_mode),
                path.stat().st_mtime_ns,
                path.stat().st_ino,
            )
            for path in self.source.iterdir()
            if path.is_file()
        }

    @contextlib.contextmanager
    def observe_snapshot_connections(self, *, after_copy=None):
        connect = sqlite3.connect
        seen = []

        def copied_connection(database_uri, **kwargs):
            self.assertNotIn(self.source.as_uri(), database_uri)
            if not seen and after_copy is not None:
                after_copy()
            seen.append(database_uri)
            return connect(database_uri, **kwargs)

        with patch.object(restore.sqlite3, 'connect', side_effect=copied_connection):
            yield seen

    def change_original(self):
        with self.database.open('ab') as stream:
            stream.write(b'simulated external writer')

    def _assert_committed_copy(self, destination):
        with contextlib.closing(sqlite3.connect(destination)) as db:
            self.assertEqual(
                db.execute('SELECT * FROM records').fetchall(), [(7, 'committed WAL content')]
            )

    def _assert_wal_source_untouched(self, before):
        self.assertEqual(before, self.state())
        self.assertFalse(Path(str(self.database) + '-shm').exists())

    def test_wal_copy_shares_database_deadline(self):
        self.database.write_bytes(b'db')
        Path(str(self.database) + '-wal').write_bytes(b'wal')
        before = self.state()
        with patch.object(restore.time, 'monotonic', side_effect=[0, 119, 120]):
            with self.assertRaisesRegex(ValueError, 'exceeded its time budget'):
                with restore.private_database_snapshot(self.database):
                    self.fail('An expired WAL must not be exposed to SQLite')
        self.assertEqual(self.state(), before)

    def test_replaced_source_is_rejected_after_open(self):
        self.database.write_bytes(b'original')
        replacement = self.source / 'replacement'
        replacement.write_bytes(b'replaced')
        original_open = os.open

        def replace_at_open(path, flags, *args, **kwargs):
            if path == self.database:
                replacement.replace(self.database)
            return original_open(path, flags, *args, **kwargs)

        with patch.object(restore.os, 'open', side_effect=replace_at_open):
            with self.assertRaisesRegex(ValueError, 'changed before private copy'):
                with restore.private_database_snapshot(self.database):
                    self.fail('A replaced source must not be copied')
        self.assertEqual(self.database.read_bytes(), b'replaced')

    def test_new_journal_during_verification_discards_copy(self):
        self.database.write_bytes(b'original')
        with self.assertRaisesRegex(ValueError, 'changed during verification'):
            with restore.private_database_snapshot(self.database) as (copy, _):
                self.assertEqual(copy.read_bytes(), b'original')
                Path(str(self.database) + '-journal').write_bytes(b'created later')
        self.assertFalse(copy.exists())
        self.assertEqual(self.database.read_bytes(), b'original')

    def test_wal_without_shm_is_read_only_and_included(self):
        self.create(wal=True)
        before = self.state()
        with self.observe_snapshot_connections() as seen:
            self.assertEqual(
                restore.snapshot_rows(self.database, 'SELECT * FROM records'),
                [(7, 'committed WAL content')],
            )
        self.assertEqual(len(seen), 1)
        self._assert_wal_source_untouched(before)

    def test_regular_database_is_unchanged(self):
        self.create()
        before = self.state()
        self.assertEqual(
            restore.snapshot_rows(self.database, 'SELECT COUNT(*) FROM records'), [(1,)]
        )
        self.assertEqual(before, self.state())

    def test_private_backup_keeps_committed_wal_without_sqlite_opening_original(self):
        self.create(wal=True)
        before = self.state()
        destination = self.root / 'copy.sqlite'
        with self.observe_snapshot_connections() as seen:
            restore.backup_database_snapshot(self.database, destination)
        self.assertEqual(len(seen), 2)
        self._assert_committed_copy(destination)
        self._assert_wal_source_untouched(before)

    @unittest.skipIf(
        os.name == 'nt' or getattr(os, 'geteuid', lambda: 0)() == 0,
        'Read-only source directory needs hosted unprivileged POSIX user',
    )
    def test_backup_from_nonwritable_wal_directory_reproduces_and_fixes_failure(self):
        self.create(wal=True)
        for path in self.source.iterdir():
            path.chmod(0o400)
        self.source.chmod(0o500)
        before = self.state()
        try:
            # The former direct mode=ro approach still needs a writable SHM path.
            with self.assertRaises(sqlite3.OperationalError):
                incoming = sqlite3.connect(self.database.as_uri() + '?mode=ro', uri=True)
                outgoing = sqlite3.connect(self.root / 'old-failed.sqlite')
                try:
                    incoming.backup(outgoing)
                finally:
                    incoming.close()
                    outgoing.close()
            destination = self.root / 'copied.sqlite'
            restore.backup_database_snapshot(self.database, destination)
            self._assert_committed_copy(destination)
            self._assert_wal_source_untouched(before)
        finally:
            self.source.chmod(0o700)
            for path in self.source.iterdir():
                path.chmod(0o600)

    def test_missing_scratch_space_fails_before_connect_or_output(self):
        self.create(wal=True)
        before = self.state()
        destination = self.root / 'copy.sqlite'
        with (
            patch.object(restore.shutil, 'disk_usage', return_value=SimpleNamespace(free=0)),
            self.observe_snapshot_connections() as seen,
        ):
            for operation in (
                lambda: restore.snapshot_rows(self.database, 'SELECT * FROM records'),
                lambda: restore.backup_database_snapshot(self.database, destination),
            ):
                with self.assertRaisesRegex(ValueError, 'Insufficient space'):
                    operation()
        self.assertEqual(seen, [])
        self.assertFalse(destination.exists())
        self._assert_wal_source_untouched(before)

    def test_expired_backup_does_not_reuse_an_incomplete_output(self):
        self.create(wal=True)
        before = self.state()
        destination = self.root / 'expired.sqlite'
        with patch.object(restore, 'time') as clock:
            clock.monotonic.return_value = 0

            def expire():
                # The private copy has finished. Expire during SQLite backup.
                clock.monotonic.return_value = 121

            with self.observe_snapshot_connections(after_copy=expire) as seen:
                with self.assertRaisesRegex(ValueError, 'Database backup exceeded'):
                    restore.backup_database_snapshot(self.database, destination)
            self.assertEqual(len(seen), 2)
        self._assert_wal_source_untouched(before)

        failed = destination.read_bytes()
        with self.assertRaises(FileExistsError):
            restore.backup_database_snapshot(self.database, destination)
        self.assertEqual(destination.read_bytes(), failed)
        fresh = self.root / 'fresh.sqlite'
        restore.backup_database_snapshot(self.database, fresh)
        self._assert_committed_copy(fresh)
        self._assert_wal_source_untouched(before)

    def test_backup_refuses_existing_output_and_rollback_source(self):
        self.create()
        destination = self.root / 'kept.sqlite'
        destination.write_bytes(b'preserve existing output')
        before = self.state()
        with self.assertRaises(FileExistsError):
            restore.backup_database_snapshot(self.database, destination)
        self.assertEqual(destination.read_bytes(), b'preserve existing output')
        Path(str(self.database) + '-journal').write_bytes(b'needs recovery')
        with self.assertRaisesRegex(ValueError, 'rollback journal'):
            restore.backup_database_snapshot(self.database, self.root / 'never-created.sqlite')
        self.assertFalse((self.root / 'never-created.sqlite').exists())
        Path(str(self.database) + '-journal').unlink()
        self.assertEqual(before, self.state())

    def test_backup_rejects_original_change_during_sqlite_operation(self):
        self.create()
        with self.observe_snapshot_connections(after_copy=self.change_original) as seen:
            with self.assertRaisesRegex(ValueError, 'changed during verification'):
                restore.backup_database_snapshot(self.database, self.root / 'copy.sqlite')
        self.assertEqual(len(seen), 2)

    def test_rollback_journal_is_not_recovered(self):
        self.create()
        Path(str(self.database) + '-journal').write_bytes(b'nonempty interrupted transaction')
        before = self.state()
        with self.assertRaisesRegex(ValueError, 'rollback journal'):
            restore.snapshot_rows(self.database, 'SELECT * FROM records')
        self.assertEqual(before, self.state())

    def test_nonselect_is_rejected_without_opening_sqlite(self):
        self.create()
        before = self.state()
        with patch.object(restore.sqlite3, 'connect') as connect:
            with self.assertRaises(ValueError):
                restore.snapshot_rows(self.database, 'DELETE FROM records')
            connect.assert_not_called()
        self.assertEqual(before, self.state())

    def test_corrupt_database_never_changes_original(self):
        self.database.write_bytes(b'not a SQLite database')
        before = self.state()
        with self.assertRaises(sqlite3.DatabaseError):
            restore.snapshot_rows(self.database, 'SELECT * FROM records')
        self.assertEqual(before, self.state())

    def test_change_during_query_is_rejected(self):
        self.create()
        with self.observe_snapshot_connections(after_copy=self.change_original) as seen:
            with self.assertRaisesRegex(ValueError, 'changed during verification'):
                restore.snapshot_rows(self.database, 'SELECT * FROM records')
        self.assertEqual(len(seen), 1)

    @unittest.skipIf(os.name == 'nt', 'UNIX no-follow behavior is tested by hosted CI')
    def test_symlink_replacement_is_not_followed(self):
        self.create()
        protected = self.root / 'protected'
        protected.write_bytes(b'never opened')
        real_open = os.open

        def swap(path, flags, *args, **kwargs):
            if Path(path) == self.database:
                self.database.unlink()
                self.database.symlink_to(protected)
            return real_open(path, flags, *args, **kwargs)

        with patch.object(restore.os, 'open', side_effect=swap):
            with self.assertRaises(OSError):
                restore.snapshot_rows(self.database, 'SELECT * FROM records')
        self.assertEqual(protected.read_bytes(), b'never opened')

    @unittest.skipIf(os.name == 'nt', 'UNIX absolute backup layout')
    def test_complete_restore_check_keeps_original_wal_inventory(self):
        self.create(wal=True)
        before = self.state()
        restored = self.root / 'restored'
        copy = restored / str(self.source).lstrip('/')
        copy.parent.mkdir(parents=True)
        shutil.copytree(self.source, copy)
        restore.verify_restored(
            restored,
            [str(self.source)],
            [{'path': str(self.database), 'query': 'SELECT * FROM records'}],
        )
        self.assertEqual(before, self.state())
        self.assertFalse(Path(str(copy / self.database.name) + '-shm').exists())


if __name__ == '__main__':
    unittest.main()
