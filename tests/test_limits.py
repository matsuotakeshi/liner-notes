"""Boundary regression: generated >10k journals plus live mutations, reload/compact."""

import pathlib
import sys
import tempfile
import struct
import subprocess
import shutil
from journal_fixture import journal_checksum
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, mark
from test_mail import send, read as mail_read
from chat_fixture import command
from test_notes import page


def checksum(row):
    h = journal_checksum(row[:-4])
    struct.pack_into('<I', row, len(row) - 4, h)


def seed_records(binary, board, users):
    server = Server(binary, board, members=users)
    author = Client(server.port)
    peer = Client(server.port)
    try:
        auth(author, 'alice', True)
        auth(peer, 'bob', True)
        post(author, 'needle', 'payload')
        send(author, 'bob', 'needle-mail', 'payload')
    finally:
        author.close()
        peer.close()
        server.close()


def extend_article_journal(board):
    # Clone valid persisted records, recomputing every ID/checksum. All belong
    # to alice, exercising >1000 cumulative author count as well as >10000 IDs.
    raw = board.read_bytes()
    row = bytearray(raw[8:])
    journal = bytearray(raw[:8])
    for record_id in range(1, 10006):
        struct.pack_into('<II', row, 0, record_id, 1 if record_id > 1 else 0)
        checksum(row)
        journal.extend(row)
    board.write_bytes(journal)


def extend_mail_journal(mail):
    raw = mail.read_bytes()
    row = bytearray(raw[8:])
    journal = bytearray(raw[:8])
    for record_id in range(1, 10006):
        struct.pack_into('<II', row, 4, record_id, record_id)
        checksum(row)
        journal.extend(row)
    mail.write_bytes(journal)


def check_high_ids(binary, root, board, users):
    admins = root / 'admins'
    admins.write_text('1\n')
    server = Server(binary, board, members=users, admins=admins)
    author = Client(server.port)
    peer = Client(server.port)
    try:
        auth(author, 'alice')
        auth(peer, 'bob')
        assert read(author, 10001)[0] == 1
        mark(author, 10001)
        mark(author, 10002, False)
        assert post(author, 'beyond', 'more', 10001) == 10006
        assert send(author, 'bob', 'beyond-mail', 'more') == 10006
        assert b'payload' in mail_read(peer, 10001)
        command(author, 'MAIL 0', b'MAIL CLOSED')
        _, rows, _ = page(author, 'SEARCHFROM 10001 needle')
        assert any(b'10001' in result_row for result_row in rows)
        command(author, 'RETITLE 10001 changed', b'RETITLED')
        command(author, 'WITHDRAW 10002 CONFIRM', b'WITHDRAW SAVED')
        command(author, 'HIDE 10003', b'HIDDEN')
        command(author, 'RESTORE 10003', b'RESTORED')
        command(author, 'MAIL DELETE 10002', b'MAIL DELETE CONFIRM')
        command(author, 'Y', b'MAIL DELETED 10002')
    finally:
        author.close()
        peer.close()
        server.close()


def compact_journals(board, mail):
    tool = pathlib.Path(__file__).resolve().parents[1] / 'scripts/notes_compact.py'
    for kind, path in [('board', board), ('mail', mail)]:
        compacted = path.with_suffix('.compact')
        subprocess.run(
            [sys.executable, str(tool), kind, str(path), str(compacted)],
            check=True,
            capture_output=True,
        )
        shutil.copyfile(compacted, path)


def check_after_compaction(binary, board, users):
    server = Server(
        binary,
        board,
        members=users,
        options=['--max-articles', '0', '--max-mail', '0', '--max-user-posts', '0'],
    )
    author = Client(server.port)
    peer = Client(server.port)
    try:
        auth(author, 'alice')
        auth(peer, 'bob')
        _, rows, _ = page(author, 'UNREAD 0 10001')
        assert not any(row.startswith(b'#10001 ') for row in rows)
        assert read(author, 10001)[1] == 'changed'
        assert post(author, 'after', 'more', 10006) == 10007
        assert send(author, 'bob', 'after', 'more') == 10007
        assert mail_read(peer, 10002) == b'MAIL ERROR unavailable'
        assert b'payload' in mail_read(peer, 10001)
    finally:
        author.close()
        peer.close()
        server.close()


def check_lower_limits(binary, board, users):
    # Lowering a quota never prevents loading or reading existing data.
    for options in (
        ['--max-articles', '10000'],
        ['--max-user-posts', '1000'],
        ['--max-mail', '10000'],
    ):
        server = Server(binary, board, members=users, options=options)
        author = Client(server.port)
        try:
            auth(author, 'alice')
            read(author, 10007)
            if options[0] == '--max-mail':
                command(author, 'MAIL SEND bob limit', b'MAIL EDIT')
                author.send(b'body\n.\n')
                assert b'MAIL ERROR' in author.line()
            else:
                command(author, 'POST limit', b'EDIT')
                author.send(b'body\n.\n')
                author.expect(b'ERR board full')
        finally:
            author.close()
            server.close()


def check_draft_rejected(binary, board, users):
    server = Server(binary, board, members=users, options=['--max-user-posts', '1'])
    author, peer = Client(server.port), Client(server.port)
    try:
        auth(author, 'alice', True)
        auth(peer, 'alice')
        command(author, 'POST waiting-draft', b'EDIT')
        assert post(peer, 'committed-first', 'retained body') == 1
        before = board.read_bytes()
        author.send(b'late body\n.\n')
        author.expect(b'ERR board full')
        assert board.read_bytes() == before
        assert read(peer, 1)[1] == 'committed-first'
        command(peer, 'READ 2', b'ERR no article')
    finally:
        author.close()
        peer.close()
        server.close()


def check_next_id_after_restart(binary, board, users):
    server = Server(binary, board, members=users)
    author = Client(server.port)
    try:
        auth(author, 'alice')
        assert read(author, 1)[2] == 'retained body\r\n'
        assert post(author, 'after-restart', 'next body') == 2
    finally:
        author.close()
        server.close()


def check_concurrent_draft_quota(binary):
    # Editing admission is not a reservation: another session can consume the
    # member quota before this draft is committed. Recheck without consuming an ID.
    with tempfile.TemporaryDirectory(prefix='post-core-quota-') as d:
        directory = pathlib.Path(d)
        board = directory / 'board'
        users = directory / 'users'
        check_draft_rejected(binary, board, users)
        check_next_id_after_restart(binary, board, users)
    print(
        'PASS: commit rechecks concurrent member quota; rejected draft preserves bytes and next ID across restart'
    )


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='limits56-') as d:
        root = pathlib.Path(d)
        board = root / 'board'
        users = root / 'users'
        seed_records(binary, board, users)
        extend_article_journal(board)
        mail = root / 'users.mail'
        extend_mail_journal(mail)
        check_high_ids(binary, root, board, users)
        compact_journals(board, mail)
        check_after_compaction(binary, board, users)
        check_lower_limits(binary, board, users)
    check_concurrent_draft_quota(binary)
    print(
        'PASS: >1000 per-author / >10000 article-mail IDs; reply/search/read/delete/moderation/compaction/restart; quotas and monotonic IDs'
    )


if __name__ == '__main__':
    run(sys.argv[1])
