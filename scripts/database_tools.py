"""Offline, copy-only SQLite migration and logical backup for Liner notes.

The authoritative DB stores portable streams as structured rows or legacy
4 KiB blocks, plus relational settings. Derived indexes and public/private
file payloads are separate. Logical exports retain their storage layout and
compatibility with the audited compactors.
"""

from pathlib import Path
import contextlib
import hashlib
import json
import os
import shutil
import sqlite3
import tempfile
import subprocess
import maintenance

BLOCK = 4096
STREAM_LIST = '.liner-sqlite-streams.json'
LAYOUT = '.liner-storage-layout.json'
TABLES = {
    'board_deletions': 'board INTEGER PRIMARY KEY,actor INTEGER,depth INTEGER,done INTEGER',
    'ui_preferences': 'user INTEGER PRIMARY KEY CHECK(user>0),profile TEXT NOT NULL CHECK(length(profile) BETWEEN 1 AND 31)',
    'display_languages': 'user INTEGER PRIMARY KEY CHECK(user>0),tag TEXT NOT NULL CHECK(length(tag) BETWEEN 2 AND 23)',
    'display_themes': 'user INTEGER PRIMARY KEY CHECK(user>0),theme INTEGER NOT NULL CHECK(theme BETWEEN 1 AND 3)',
    'terminal_charsets': 'user INTEGER PRIMARY KEY CHECK(user>0),encoding INTEGER NOT NULL CHECK(encoding BETWEEN 0 AND 3)',
    'menu_preferences': 'id INTEGER PRIMARY KEY,value INTEGER',
    'guest_boards': 'id INTEGER PRIMARY KEY,value INTEGER',
    'news_scoped': 'user INTEGER,kind INTEGER,scope TEXT,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind,scope)',
    'news': 'user INTEGER,kind INTEGER,stamp INTEGER NOT NULL,PRIMARY KEY(user,kind)',
    'wani_board_views': 'board INTEGER PRIMARY KEY CHECK(board BETWEEN 0 AND 1024),mode INTEGER NOT NULL CHECK(mode IN (1,2))',
    'net_cock_mode': 'user INTEGER PRIMARY KEY CHECK(user>0),mode INTEGER NOT NULL CHECK(mode IN (0,1))',
    'net_cock_subscriptions': 'user INTEGER NOT NULL CHECK(user>0),board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,board)',
    'wani_subscriptions': 'user INTEGER NOT NULL CHECK(user>0),board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,board)',
    'mmm_board_labels': 'board INTEGER PRIMARY KEY CHECK(board BETWEEN 1 AND 1024),label TEXT NOT NULL UNIQUE CHECK(length(label) BETWEEN 1 AND 31)',
    'mmm_scanlist': 'user INTEGER NOT NULL CHECK(user>0),position INTEGER NOT NULL CHECK(position BETWEEN 1 AND 64),board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,position),UNIQUE(user,board)',
    'mmm_signatures': 'user INTEGER PRIMARY KEY CHECK(user>0),body TEXT NOT NULL CHECK(length(CAST(body AS BLOB))<=2048),automatic INTEGER NOT NULL CHECK(automatic IN (0,1))',
    'big_model_scanlist': 'user INTEGER NOT NULL CHECK(user>0),position INTEGER NOT NULL CHECK(position BETWEEN 1 AND 64),board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,position),UNIQUE(user,board)',
    'wwiv_scanlist': 'user INTEGER NOT NULL CHECK(user>0),position INTEGER NOT NULL CHECK(position BETWEEN 1 AND 64),board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,position),UNIQUE(user,board)',
    'erika_scanlist': 'user INTEGER NOT NULL CHECK(user>0),position INTEGER NOT NULL CHECK(position BETWEEN 1 AND 64),board INTEGER NOT NULL CHECK(board BETWEEN 1 AND 1024),PRIMARY KEY(user,position),UNIQUE(user,board)',
    'mmm_scan_rules': 'user INTEGER NOT NULL CHECK(user>0),position INTEGER NOT NULL CHECK(position BETWEEN 1 AND 64),board INTEGER NOT NULL CHECK(board BETWEEN 0 AND 1024),pattern TEXT NOT NULL CHECK(length(pattern)<=31),excluded INTEGER NOT NULL CHECK(excluded IN (0,1)),mode INTEGER NOT NULL CHECK(mode IN (0,1,2)),PRIMARY KEY(user,position)',
    'delegated': 'board INTEGER,gid INTEGER,PRIMARY KEY(board,gid)',
    'group_moves': 'board INTEGER PRIMARY KEY,actor INTEGER,source INTEGER,destination INTEGER,done INTEGER',
    'applications': 'user INTEGER,field TEXT,value TEXT,PRIMARY KEY(user,field)',
    'conference_rooms': 'id INTEGER PRIMARY KEY CHECK(id BETWEEN 1 AND 1500),title TEXT NOT NULL CHECK(length(CAST(title AS BLOB)) BETWEEN 1 AND 80)',
    'conference_lines': 'id INTEGER PRIMARY KEY AUTOINCREMENT CHECK(id BETWEEN 1 AND 2147483646),room INTEGER NOT NULL REFERENCES conference_rooms(id),user INTEGER NOT NULL CHECK(user>0),name TEXT NOT NULL CHECK(length(CAST(name AS BLOB)) BETWEEN 1 AND 80),stamp INTEGER NOT NULL CHECK(stamp>=0),body TEXT NOT NULL CHECK(length(CAST(body AS BLOB)) BETWEEN 1 AND 512),UNIQUE(room,id)',
    'topic_lines': "id INTEGER PRIMARY KEY CHECK(id BETWEEN 1 AND 2147483646),user INTEGER NOT NULL CHECK(user>0),name TEXT NOT NULL,stamp INTEGER NOT NULL,body TEXT NOT NULL,deleted INTEGER NOT NULL DEFAULT 0 CHECK(deleted IN (0,1))",
    'topic_read': 'user INTEGER PRIMARY KEY CHECK(user>0),through INTEGER NOT NULL REFERENCES topic_lines(id)',
    'conference_read': 'user INTEGER NOT NULL CHECK(user>0),room INTEGER NOT NULL REFERENCES conference_rooms(id),through INTEGER NOT NULL,PRIMARY KEY(user,room),FOREIGN KEY(room,through) REFERENCES conference_lines(room,id)',
    'link_articles': 'board INTEGER NOT NULL,origin TEXT NOT NULL,article TEXT NOT NULL,local_id INTEGER UNIQUE NOT NULL,revision INTEGER NOT NULL,kind TEXT NOT NULL,author TEXT NOT NULL,alias TEXT NOT NULL,created INTEGER NOT NULL,parent INTEGER NOT NULL,title TEXT NOT NULL,body_hash TEXT NOT NULL,done INTEGER NOT NULL,actor INTEGER NOT NULL,PRIMARY KEY(board,origin,article)',
}
MAGICS = {
    b'RTMEMB01',
    b'LNMAIL01',
    b'LNVLT001',
    b'LNBDP001',
    b'LNBMOV01',
    b'LNBACC01',
    b'LNCAT001',
    b'LNSIG001',
    b'LNDOWN01',
    b'LNCHAT01',
    b'LNULOCK1',
    b'LNUSER01',
    b'LNPROF01',
    b'RTMOD001',
    b'RTEXTRA1',
    b'LNACTV01',
} | {f'RTBOARD{i}'.encode() for i in range(1, 6)}


def snapshot_database(database, snapshot):
    # Opening a WAL database with mode=ro still creates -wal and -shm beside
    # the original. Work under the station lock and let SQLite rebuild its
    # shared-memory index in a private directory. Never drop committed WAL pages.
    def inputs():
        files = {}
        for suffix in ('', '-wal', '-journal'):
            source = Path(str(database) + suffix)
            try:
                signature = maintenance.signature(source)
            except FileNotFoundError:
                if not suffix:
                    raise
                continue
            maintenance.need(
                source.is_file() and not source.is_symlink() and signature[3] == 1,
                'Unsafe SQLite backup input',
            )
            files[suffix] = signature
        return files

    before = inputs()
    for suffix, signature in before.items():
        fd = os.open(str(database) + suffix, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(fd, 'rb') as src, Path(str(snapshot) + suffix).open('xb') as dst:
            info = os.fstat(src.fileno())
            maintenance.need(
                (info.st_dev, info.st_ino) == signature[:2], 'SQLite backup input replaced'
            )
            shutil.copyfileobj(src, dst, maintenance.CHUNK)
            maintenance.need(dst.tell() == signature[4], 'SQLite backup input size changed')
    maintenance.need(before == inputs(), 'SQLite backup input changed')


@contextlib.contextmanager
def locked(database, scratch):
    import fcntl

    database = Path(database)
    maintenance.need(database.is_file() and not database.is_symlink(), 'Missing or unsafe database')
    fd = os.open(str(database) + '.lock', os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    try:
        fcntl.lockf(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        with contextlib.ExitStack() as stack:
            tmp = stack.enter_context(
                tempfile.TemporaryDirectory(prefix='.liner-db-read-', dir=scratch)
            )
            snapshot = Path(tmp) / 'source.sqlite'
            snapshot_database(database, snapshot)
            db = stack.enter_context(
                contextlib.closing(sqlite3.connect(snapshot.as_uri() + '?mode=ro', uri=True))
            )
            maintenance.need(
                db.execute('pragma integrity_check').fetchall() == [('ok',)],
                'SQLite integrity check failed',
            )
            maintenance.need(
                db.execute('select version from storage_meta where id=1').fetchone()
                in ((1,), (2,), (3,), (4,), (5,)),
                'Unknown storage schema',
            )
            maintenance.need(
                not db.execute('pragma foreign_key_check').fetchone(),
                'SQLite relationship check failed',
            )
            if db.execute('select version from storage_meta where id=1').fetchone() == (5,):
                from normalized_fields import validate_relations

                validate_relations(db)
            yield db
    finally:
        os.close(fd)


def copy_instance(root, destination, exclude=()):
    root = Path(root).resolve()
    destination = Path(destination)
    files, directories = maintenance.inventory(root)
    destination.mkdir(mode=0o700)
    for name in directories:
        (destination / name).mkdir(mode=0o700, parents=True, exist_ok=True)
    for name in files:
        if name in exclude:
            continue
        target = destination / name
        target.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        shutil.copy2(root / name, target)
        target.chmod(0o700 if target.stat().st_mode & 0o111 else 0o600)
    return destination


def _copy_feature_tables(source, destination):
    """Rebuild the known settings tables inside the caller's transaction.

    Older stations may lack individual tables or the entire settings database.
    Only names and definitions from TABLES are used as SQL identifiers and DDL.
    """
    for table, columns in TABLES.items():
        destination.execute(f'CREATE TABLE {table}({columns})')
        if (
            source is None
            or not source.execute(
                "select 1 from sqlite_master where type='table' and name=?", (table,)
            ).fetchone()
        ):
            continue
        for row in source.execute(f'SELECT * FROM {table}'):
            placeholders = ','.join('?' for _ in row)
            destination.execute(f'INSERT INTO {table} VALUES({placeholders})', row)


def _export_record_stream(db, ident, length, writer):
    """Replay a structured stream to a file or digest, returning False for legacy blocks."""
    record = db.execute('SELECT kind,magic FROM record_streams WHERE stream=?', (ident,)).fetchone()
    if not record:
        return False

    import structured_db

    structured_db.export(db, ident, *record, length, writer)
    return True


def _export_blocks(db, ident, length, f):
    """Require complete, contiguous storage blocks before accepting a file export."""
    remaining = length
    number = 0
    for index, data in db.execute(
        'select number,value from blocks where stream=? order by number', (ident,)
    ):
        maintenance.need(
            index == number and len(data) == BLOCK and remaining > 0,
            'Missing, extra or invalid storage block',
        )
        n = min(remaining, BLOCK)
        f.write(data[:n])
        remaining -= n
        number += 1
    maintenance.need(remaining == 0, 'Truncated storage stream')


def export_streams(db, destination, board):
    names = []
    for ident, name, length in db.execute('select id,name,length from streams order by id'):
        name = maintenance.relative(name)
        maintenance.need(length >= 0, 'Negative stream length')
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        with target.open('wb') as f:
            target.chmod(0o600)
            structured = db.execute(
                "SELECT 1 FROM sqlite_master WHERE name='record_streams'"
            ).fetchone()
            if not structured or not _export_record_stream(db, ident, length, f):
                _export_blocks(db, ident, length, f)
            f.flush()
            os.fsync(f.fileno())
        names.append(name)
    features = destination / (maintenance.relative(board) + '.features.sqlite')
    if features.exists():
        features.unlink()
    with contextlib.closing(sqlite3.connect(features)) as out, out:
        features.chmod(0o600)
        _copy_feature_tables(db, out)
    (destination / STREAM_LIST).write_text(json.dumps(names), encoding='utf8')
    (destination / STREAM_LIST).chmod(0o600)
    return names


def export_instance(root, database, board, destination):
    root = Path(root).resolve()
    database = Path(database).resolve()
    destination = Path(destination).absolute()
    maintenance.outside(destination, root)
    relative_db = database.relative_to(root).as_posix()
    with locked(database, destination.parent) as db:
        sidecars = {relative_db + suffix for suffix in ('', '.lock', '-wal', '-shm', '-journal')}
        copy_instance(root, destination, sidecars)
        names = export_streams(db, destination, board)
        (destination / LAYOUT).write_text(
            json.dumps(
                {'schema': db.execute('SELECT version FROM storage_meta WHERE id=1').fetchone()[0]}
            ),
            encoding='utf8',
        )
        (destination / LAYOUT).chmod(0o600)
    return {'operation': 'db-export', 'directory': str(destination), 'streams': len(names)}


def import_copy(root, board, members, database='liner.sqlite', structured=False, tools_dir=None):
    # Publish only a fully verified candidate. A killed/failed conversion cannot
    # leave a partial DB under the final name. The outer restore marker remains.
    root = Path(root).resolve()
    final = root / maintenance.relative(database)
    maintenance.need(
        not final.exists() and not final.is_symlink(), 'Database output already exists'
    )
    final.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    with tempfile.TemporaryDirectory(prefix='.db-import-', dir=final.parent) as tmp:
        candidate = Path(tmp) / 'candidate.sqlite'
        result = _import_copy(
            root, board, members, database, structured, tools_dir, _target=candidate
        )
        with candidate.open('r+b') as f:
            os.fsync(f.fileno())
        os.link(candidate, final)  # Atomic no-clobber publication on this filesystem.
        maintenance.sync_directory(final.parent)
    result['database'] = str(final)
    return result


def _import_stream_names(root, board, members):
    files, _ = maintenance.inventory(root, allow_incomplete=True)
    if (root / STREAM_LIST).exists():
        names = json.loads((root / STREAM_LIST).read_text(encoding='utf8'))
        maintenance.need(
            isinstance(names, list) and len(names) == len(set(names)), 'Invalid stream inventory'
        )
        names = [maintenance.relative(n) for n in names]
    else:
        names = []
        for name in files:
            if name.endswith('.sqlite'):
                continue
            with (root / name).open('rb') as f:
                magic = f.read(8)
            if magic in MAGICS:
                names.append(name)
    maintenance.need(board in names and members in names, 'Board/member streams missing')
    return names


def _create_import_target(root, target, names, structured, tools_dir):
    target.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    if structured:
        # Reuse the runtime's record decoder rather than a second Python codec.
        directory = Path(
            tools_dir
            or os.environ.get('LINER_NOTES_TOOLS_DIR')
            or Path(__file__).resolve().parents[1]
        )
        converter = directory / 'liner-notes-dbconvert'
        if not converter.exists():
            converter = directory / 'dbconvert'
        maintenance.need(
            converter.is_file() and os.access(converter, os.X_OK),
            'Build/install dbconvert before structured migration',
        )
        with tempfile.TemporaryDirectory(prefix='.structured-', dir=target.parent) as tmp:
            converted = Path(tmp) / target.name
            subprocess.run(
                [str(converter.resolve()), str(converted.resolve()), str(root.resolve())],
                input=('\n'.join(names) + '\n').encode('utf8'),
                check=True,
            )
            # Refuse overwrite even if a destination appeared while conversion ran.
            os.link(converted, target)
            converted.unlink()
    else:
        fd = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.close(fd)


def _prepare_import_schema(db, structured):
    if not structured:
        db.executescript(
            'PRAGMA synchronous=FULL;CREATE TABLE storage_meta(id INTEGER PRIMARY KEY CHECK(id=1),version INTEGER NOT NULL,uuid BLOB NOT NULL);INSERT INTO storage_meta VALUES(1,1,randomblob(16));CREATE TABLE streams(id INTEGER PRIMARY KEY,name TEXT UNIQUE NOT NULL,length INTEGER NOT NULL DEFAULT 0,revision INTEGER NOT NULL DEFAULT 0);CREATE TABLE blocks(stream INTEGER NOT NULL REFERENCES streams(id) ON DELETE CASCADE,number INTEGER NOT NULL,value BLOB NOT NULL CHECK(length(value)=4096),PRIMARY KEY(stream,number)) WITHOUT ROWID;'
        )
    schema = db.execute('SELECT version FROM storage_meta WHERE id=1').fetchone()
    maintenance.need(
        schema in ((2,), (3,), (4,), (5,)) if structured else schema == (1,),
        'Unsupported converter storage schema',
    )
    return schema


def _import_blocks(db, root, names):
    for name in names:
        path = root / name
        maintenance.need(path.is_file() and not path.is_symlink(), 'Missing stream: ' + name)
        ident = db.execute(
            'INSERT INTO streams(name,length,revision) VALUES(?,?,1)',
            (name, path.stat().st_size),
        ).lastrowid
        number = 0
        with path.open('rb') as f:
            while data := f.read(BLOCK):
                db.execute(
                    'INSERT INTO blocks VALUES(?,?,?)',
                    (ident, number, data.ljust(BLOCK, b'\0')),
                )
                number += 1


def _import_features(db, root, board):
    features = root / (board + '.features.sqlite')
    with contextlib.ExitStack() as stack:
        source = (
            stack.enter_context(
                contextlib.closing(sqlite3.connect(features.as_uri() + '?mode=ro', uri=True))
            )
            if features.exists()
            else None
        )
        _copy_feature_tables(source, db)


def _verify_import_relations(db, schema):
    maintenance.need(
        db.execute('pragma integrity_check').fetchone() == ('ok',),
        'Migrated database is invalid',
    )
    maintenance.need(
        not db.execute('pragma foreign_key_check').fetchone(),
        'Migrated relationships are invalid',
    )
    # An explicitly selected installed converter may belong to the old package
    # during pre-upgrade restore verification. Audit the schema it actually wrote;
    # only schema 5 has normalized attribute tables. Older schemas still undergo
    # integrity/FK checks and byte-exact reconstruction of every stream below.
    if schema == (5,):
        from normalized_fields import validate_relations

        validate_relations(db)


class _DigestWriter:
    """Feed reconstructed records into the digest of just this stream."""

    def __init__(self, digest):
        self.digest = digest

    def write(self, data):
        self.digest.update(data)


def _verify_import_streams(db, root, structured):
    # Verify every byte against the source, not just row counts.
    for ident, name, length in db.execute('select id,name,length from streams'):
        h = hashlib.sha256()
        remaining = length
        if structured and _export_record_stream(db, ident, length, _DigestWriter(h)):
            remaining = 0
        else:
            for (data,) in db.execute(
                'select value from blocks where stream=? order by number', (ident,)
            ):
                n = min(remaining, BLOCK)
                h.update(data[:n])
                remaining -= n
        with (root / name).open('rb') as f:
            expected = hashlib.file_digest(f, 'sha256').digest()
        maintenance.need(
            remaining == 0 and h.digest() == expected, 'Migration hash mismatch: ' + name
        )


def _import_coverage(db, names, structured):
    coverage = []
    if structured:
        for kind, count in db.execute(
            'SELECT kind,count(*) FROM record_streams GROUP BY kind ORDER BY kind'
        ):
            coverage.append({'kind': kind, 'streams': count})
        legacy = db.execute(
            'SELECT count(*) FROM streams WHERE id NOT IN (SELECT stream FROM record_streams)'
        ).fetchone()[0]
    else:
        legacy = len(names)
    return coverage, legacy


def _import_copy(
    root, board, members, database='liner.sqlite', structured=False, tools_dir=None, _target=None
):
    root = Path(root)
    database = maintenance.relative(database)
    target = _target or root / database
    maintenance.need(not target.exists(), 'Database output already exists')
    names = _import_stream_names(root, board, members)
    _create_import_target(root, target, names, structured, tools_dir)
    with contextlib.closing(sqlite3.connect(target)) as db:
        db.execute('PRAGMA foreign_keys=ON')
        schema = _prepare_import_schema(db, structured)
        db.execute('CREATE TABLE storage_imports(name TEXT PRIMARY KEY)')
        if not structured:
            _import_blocks(db, root, names)
        _import_features(db, root, board)
        db.execute("INSERT INTO storage_imports VALUES('features')")
        db.commit()
        _verify_import_relations(db, schema)
        _verify_import_streams(db, root, structured)
        coverage, legacy = _import_coverage(db, names, structured)
        maintenance.need(
            db.execute('PRAGMA wal_checkpoint(TRUNCATE)').fetchone()[0] == 0,
            'Candidate checkpoint failed',
        )
    maintenance.sync_directory(target.parent)
    return {
        'operation': 'db-import',
        'database': str(target),
        'schema': schema[0],
        'streams': len(names),
        'layout': 'structured' if structured else 'blocks',
        'verified': 'SHA-256 of every stream; integrity_check; foreign_key_check',
        'typed_streams': coverage,
        'compatibility_streams': legacy,
    }


def backup(root, database, board, members, archive):
    root = Path(root).resolve()
    archive = Path(archive).absolute()
    maintenance.outside(archive, root)
    # The service account owns root, not necessarily its parent (/var/db).
    # Keep the private working copy beside the explicitly selected output.
    with tempfile.TemporaryDirectory(prefix='liner-db-backup-', dir=archive.parent) as tmp:
        export_instance(root, database, board, Path(tmp) / 'instance')
        result = maintenance.backup(Path(tmp) / 'instance', board, members, archive)
        result['operation'] = 'db-backup'
        return result


def _restore_structured_mode(destination, override):
    layout = Path(destination) / LAYOUT
    if override is not None:
        return override
    schema = json.loads(layout.read_text(encoding='utf8'))['schema'] if layout.exists() else 1
    maintenance.need(schema in (1, 2, 3, 4, 5), 'Unknown backup storage layout')
    return schema >= 2


@contextlib.contextmanager
def _migration_marker(destination):
    marker = Path(destination) / maintenance.INCOMPLETE
    marker.write_text('SQLite migration incomplete\n')
    try:
        yield
    except Exception:
        marker.write_text('SQLite migration failed: do not start this copy\n')
        raise
    marker.unlink()
    maintenance.sync_directory(destination)


def restore(
    archive,
    destination,
    compact=False,
    reclaim=False,
    all_stores=False,
    tools_dir=None,
    database='liner.sqlite',
    structured=None,
):
    result = maintenance.restore(
        archive,
        destination,
        compact=compact,
        all_stores=all_stores,
        tools_dir=tools_dir,
        reclaim_withdrawn=reclaim,
    )
    manifest = result['manifest']
    with _migration_marker(destination):
        structured = _restore_structured_mode(destination, structured)
        result['database'] = import_copy(
            Path(destination).resolve(),
            manifest['board'],
            manifest['members'],
            database,
            structured,
            tools_dir,
        )
    result['operation'] = 'db-compact' if compact else 'db-restore'
    return result


def structure(root, database, board, members, destination, tools_dir=None):
    root = Path(root).resolve()
    destination = Path(destination).absolute()
    maintenance.outside(destination, root)
    maintenance.need(not destination.exists(), 'Destination already exists')
    with tempfile.TemporaryDirectory(prefix='liner-structure-', dir=destination.parent) as tmp:
        archive = Path(tmp) / 'source.tar.gz'
        backup(root, database, board, members, archive)
        result = restore(archive, destination, tools_dir=tools_dir, structured=True)
    result['operation'] = 'db-structure'
    return result
