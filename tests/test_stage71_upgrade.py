"""Create real 0.70 schema-2 data; open with 0.71 without an implicit migration."""

from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def check_schema_two(db):
    with closing(sqlite3.connect(db)) as connection, connection:
        assert connection.execute('SELECT version FROM storage_meta').fetchone() == (2,)
        assert not connection.execute(
            "SELECT name FROM sqlite_master WHERE name='profile_events'"
        ).fetchone()


def run(old, new):
    old, new = map(lambda path: str(Path(path).resolve()), (old, new))
    with tempfile.TemporaryDirectory(prefix='upgrade71-') as tmp:
        station = Path(tmp)
        db = station / 'liner.sqlite'
        options = ['--database-structured', str(db)]
        for binary, first in ((old, True), (new, False), (old, False)):
            server = Server(binary, station / 'notes', members=station / 'members', options=options)
            client = Client(server.port)
            try:
                auth(client, 'alice', first)
                if first:
                    assert post(client, 'Original', 'kept through update') == 1
                    assert cmd(client, 'PROFILESET HANDLE Original Handle') == b'PROFILE SAVED'
                else:
                    assert read(client, 1)[2] == 'kept through update\r\n'
                    assert any(
                        b'Original Handle' in x for x in rows(client, 'PROFILE', b'END PROFILE')
                    )
                    if binary == new:
                        assert post(client, 'New', 'still schema two') == 2
                    else:
                        assert read(client, 2)[2] == 'still schema two\r\n'
            finally:
                client.close()
                server.close()
            check_schema_two(db)
    print(
        'PASS actual 0.70 -> 0.71 -> 0.70 schema-2 reader compatibility, posts/profile preserved, no automatic schema change'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
