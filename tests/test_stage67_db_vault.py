"""Exercise inherited vault ACLs and repeated log rotation on the DB backend."""

from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile

from test_stage64_vault import exercise


def check_vault_database(database):
    with closing(sqlite3.connect(database.as_uri() + '?mode=ro', uri=True)) as db:
        assert db.execute('PRAGMA integrity_check').fetchone() == ('ok',)
        streams = {row[0] for row in db.execute('SELECT name FROM streams WHERE length > 0')}
        assert {'members', 'members.userlog', 'vault/downloads.dat'} <= streams, streams


def run(binary, ctl):
    with tempfile.TemporaryDirectory(prefix='stage67-db-vault-') as tmp:
        root = Path(tmp).resolve()
        database = root / 'liner.sqlite'
        exercise(binary, ctl, root, database=database, userlog_keep=2)
        check_vault_database(database)
    print('PASS stage67 authoritative SQLite vault, rotating receipts/userlog and restart')


if __name__ == '__main__':
    run(*sys.argv[1:])
