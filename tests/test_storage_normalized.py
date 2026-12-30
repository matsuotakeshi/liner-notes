"""Real C-created schema-5 records, independent Python export and atomic copy."""

from pathlib import Path
import contextlib
import io
import os
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
import database_tools
import normalized_fields
import notes_compact
import structured_db


class LogicalExport(unittest.TestCase):
    """Exercise the Python exporter without a native fixture generator."""

    def setUp(self):
        self.db = sqlite3.connect(':memory:')
        self.addCleanup(self.db.close)
        self.db.executescript(
            """
            CREATE TABLE storage_meta(id, version);
            INSERT INTO storage_meta VALUES(1,5);
            CREATE TABLE mail_records(stream,offset,length,record_id,parent_id,actor_id,
                recipient_id,created_at,title,body,login,salt,password_hash,attributes,
                event_type,sender_id);
            CREATE TABLE mail_format(stream,offset,draft_consumed,attachment_count,sequence,checksum);
            CREATE TABLE mail_attachments(stream,offset,ordinal,file_id);
            """
        )

    def add_mail(self, offset, ident):
        # A compact 'u' row with a one-byte body and two attachments in wire order.
        data = bytearray(133)
        data[0] = ord('u')
        data[2] = 2
        for pos, value in ((8, ident), (12, 2), (16, 3), (20, 4), (32, 1), (36, 5), (40, 1)):
            notes_compact.put(data, pos, value)
        data[124] = ord('a')
        notes_compact.put(data, 125, 11)
        notes_compact.put(data, 129, 7)
        wire = notes_compact.sealed(data)
        self.db.execute(
            "INSERT INTO mail_records VALUES(1,?,?,?,0,2,4,?,'','a','','','',x'',?,3)",
            (offset, len(wire), ident, 2**32 + 5, ord('u')),
        )
        self.db.execute(
            'INSERT INTO mail_format VALUES(1,?,0,2,0,?)',
            (offset, int.from_bytes(wire[-4:], 'little')),
        )
        self.db.executemany(
            'INSERT INTO mail_attachments VALUES(1,?,?,?)', [(offset, 1, 7), (offset, 0, 11)]
        )
        return wire

    def test_schema_four_and_five_export_identical_mail(self):
        expected = b'LNMAIL01' + self.add_mail(8, 1)
        for version in (5, 4):
            with self.subTest(version=version):
                if version == 4:
                    self.db.execute('UPDATE storage_meta SET version=4')
                    self.db.execute(
                        'UPDATE mail_records SET attributes=?', (expected[8:52] + expected[-4:],)
                    )
                output = io.BytesIO()
                structured_db.export(self.db, 1, 2, b'LNMAIL01', len(expected), output)
                self.assertEqual(output.getvalue(), expected)

    def test_corrupt_second_row_is_not_written(self):
        prefix = b'LNMAIL01' + self.add_mail(8, 1)
        offset = len(prefix)
        total = offset + len(self.add_mail(offset, 2))
        self.db.commit()
        for update, reason in (
            ('mail_records SET record_id=4294967296', 'normalized identity'),
            ('mail_records SET sender_id=1.0', 'normalized identity'),
            ('mail_records SET created_at=-1', 'normalized timestamp'),
            ('mail_records SET event_type=256', 'normalized event'),
            ("mail_records SET attributes=x'00'", 'Duplicated normalized'),
            ('mail_format SET sequence=2.5', 'normalized field'),
            ('mail_format SET attachment_count=17', 'attachment count'),
            ('mail_attachments SET ordinal=2', 'attachment relationship'),
            ('mail_format SET checksum=checksum+1', 'checksum mismatch'),
        ):
            with self.subTest(update=update):
                self.db.execute(f'UPDATE {update} WHERE offset=?', (offset,))
                output = io.BytesIO()
                with self.assertRaisesRegex(ValueError, reason):
                    structured_db.export(self.db, 1, 2, b'LNMAIL01', total, output)
                self.assertEqual(output.getvalue(), prefix)
                self.db.rollback()

    def test_fixed_event_sizes_and_checksum_boundary(self):
        for kind, length in ((4, 4096), (15, 32), (16, 512)):
            with self.subTest(kind=kind):
                data = bytearray(length - 4)
                data[0] = ord('E')
                notes_compact.put(data, 4, 1)
                wire = notes_compact.sealed(data)
                checksum = int.from_bytes(wire[-4:], 'little')
                row = [1, 8, ord('E'), 1, 0, 0, 0, b'', checksum, 0, 0]
                self.assertEqual(structured_db.event_encode(kind, row), wire)
                row[8] ^= 1
                with self.assertRaisesRegex(ValueError, 'Event checksum mismatch'):
                    structured_db.event_encode(kind, row)

    def test_vault_integer_inputs_exclude_booleans(self):
        for value in (True, 1.0, '1'):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, 'vault fields'):
                structured_db.vault_encode(
                    (ord('A'), value, 0, 0, bytes(32), '', '', '', '', '', '', b'')
                )


class Normalized(unittest.TestCase):
    def assert_export_matches_native_records(self, db, prefix):
        self.assertEqual(normalized_fields.validate_relations(db)['member_terminal'], 1)
        for kind in (1, 3, 17):
            expected = Path(str(prefix) + f'-{kind}.raw').read_bytes()
            out = io.BytesIO()
            structured_db.export(db, kind, kind, expected[:8], len(expected), out)
            self.assertEqual(out.getvalue(), expected)

    def assert_normalized_columns_and_integrity(self, db):
        for table in ('member_records', 'article_records'):
            self.assertEqual(
                db.execute('SELECT sum(length(attributes)) FROM ' + table).fetchone(), (0,)
            )
        self.assertEqual(
            db.execute(
                'SELECT group_id FROM member_event_groups WHERE offset=776 ORDER BY group_id'
            ).fetchall(),
            [(1,), (32,), (33,), (96,), (100,)],
        )
        self.assertEqual(db.execute('PRAGMA integrity_check').fetchall(), [('ok',)])
        self.assertEqual(db.execute('PRAGMA foreign_key_check').fetchall(), [])
        self.assertEqual(
            db.execute('SELECT max(length(body)) FROM article_records').fetchone(),
            (262144,),
        )
        self.assertEqual(
            db.execute(
                'SELECT iterations,length(password_hash) FROM member_registration JOIN member_records USING(stream,offset) ORDER BY offset LIMIT 1'
            ).fetchone(),
            (600000, 32),
        )

    def assert_corruption_rejected(self, db, prefix):
        # Parent ID overflow must never alias a legitimate 32-bit ID.
        db.execute('UPDATE article_records SET record_id=4294967297 WHERE offset=8')
        with self.assertRaisesRegex(ValueError, 'identity'):
            structured_db.export(db, 1, 1, b'RTBOARD5', 1, io.BytesIO())
        db.rollback()
        db.execute('DELETE FROM member_terminal')
        with self.assertRaisesRegex(ValueError, 'normalized relation'):
            normalized_fields.validate_relations(db)
        expected = Path(str(prefix) + '-3.raw').read_bytes()
        with self.assertRaisesRegex(ValueError, 'Missing normalized'):
            structured_db.export(db, 3, 3, expected[:8], len(expected), io.BytesIO())
        db.rollback()
        db.execute("UPDATE vault_records SET name='changed' WHERE offset=8")
        with self.assertRaisesRegex(ValueError, 'checksum'):
            structured_db.export(db, 17, 17, b'LNVLT001', 648, io.BytesIO())
        db.rollback()

    def test_cross_language_all_domains(self):
        binary = ROOT / (
            'test-storage-normalized.exe' if os.name == 'nt' else 'test-storage-normalized'
        )
        with tempfile.TemporaryDirectory() as tmp:
            prefix = Path(tmp) / 'fixture'
            subprocess.run([str(binary), str(prefix)], check=True, capture_output=True)
            original = prefix.with_suffix('.sqlite').read_bytes()
            with contextlib.closing(sqlite3.connect(prefix.with_suffix('.sqlite'))) as db:
                self.assert_export_matches_native_records(db, prefix)
                self.assert_normalized_columns_and_integrity(db)
                self.assert_corruption_rejected(db, prefix)
            self.assertEqual(prefix.with_suffix('.sqlite').read_bytes(), original)

    def test_legacy_body_limits(self):
        cases = [
            (1, 1168, bytes(64), 0),
            (2, 1152, b'S' + bytes(47), ord('S')),
            (3, 1152, b'D' + bytes(35), ord('D')),
        ]
        for kind, size, attributes, event in cases:
            with self.subTest(kind=kind):
                row = [
                    1,
                    8,
                    size,
                    1,
                    0,
                    1,
                    1,
                    0,
                    b'title',
                    b'b' * 1024,
                    b'',
                    b'',
                    b'',
                    attributes,
                    event,
                    1,
                ]
                self.assertEqual(len(structured_db.encode(kind, row)), size)
                row[9] += b'b'
                with self.assertRaisesRegex(ValueError, 'record body length'):
                    structured_db.encode(kind, row)

    def test_generated_descriptors_current(self):
        self.assertEqual(
            (ROOT / 'src/storage_normalized_fields.inc').read_text(), normalized_fields.c_source()
        )

    def test_failed_conversion_never_publishes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / 'notes'
            source.write_bytes(b'original')

            def broken(*args, **kwargs):
                kwargs['_target'].write_bytes(b'incomplete')
                raise OSError('injected disk full')

            with patch.object(database_tools, '_import_copy', side_effect=broken):
                with self.assertRaises(OSError):
                    database_tools.import_copy(root, 'notes', 'members', structured=True)
            self.assertFalse((root / 'liner.sqlite').exists())
            self.assertEqual(source.read_bytes(), b'original')
            self.assertEqual(list(root.glob('.db-import-*')), [])

    def test_no_clobber_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            final = root / 'liner.sqlite'

            def build(*args, **kwargs):
                kwargs['_target'].write_bytes(b'validated')
                final.write_bytes(b'concurrent owner')
                return {'database': 'temporary'}

            with patch.object(database_tools, '_import_copy', side_effect=build):
                with self.assertRaises(FileExistsError):
                    database_tools.import_copy(root, 'notes', 'members')
            self.assertEqual(final.read_bytes(), b'concurrent owner')

    @unittest.skipIf(os.name == 'nt', 'POSIX fsync directory is exercised by Hosted/native CI')
    def test_actual_import_checkpoint_and_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'notes').write_bytes(b'RTBOARD4')
            (root / 'members').write_bytes(b'RTMEMB01')
            with contextlib.closing(sqlite3.connect(root / 'notes.features.sqlite')) as features:
                features.execute(
                    'CREATE TABLE ui_preferences(user INTEGER PRIMARY KEY,profile TEXT NOT NULL)'
                )
                features.execute("INSERT INTO ui_preferences VALUES(42,'rtbbs')")
                features.commit()
            # Exercise the real importer with WAL mode, even on the blocks path.
            connect = sqlite3.connect

            def wal_connect(*args, **kwargs):
                db = connect(*args, **kwargs)
                if str(args[0]).endswith('candidate.sqlite'):
                    db.execute('PRAGMA journal_mode=WAL')
                return db

            with patch.object(database_tools.sqlite3, 'connect', side_effect=wal_connect):
                result = database_tools.import_copy(root, 'notes', 'members')
            self.assertEqual(result['streams'], 2)
            self.assertEqual(list(root.glob('.db-import-*')), [])
            self.assertFalse((root / 'liner.sqlite-wal').exists())
            # A fresh process must see both settings and stream bytes without WAL.
            script = "import sqlite3,sys; d=sqlite3.connect(sys.argv[1]); assert d.execute('SELECT profile FROM ui_preferences WHERE user=42').fetchone()==('rtbbs',); assert d.execute('SELECT count(*) FROM streams').fetchone()==(2,); assert d.execute('PRAGMA integrity_check').fetchone()==('ok',)"
            subprocess.run([sys.executable, '-c', script, str(root / 'liner.sqlite')], check=True)


if __name__ == '__main__':
    unittest.main()
