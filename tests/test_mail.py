"""Private mail boundaries, durable read/delete/reply and interactive entry."""

import pathlib
import sys
import tempfile
import subprocess
import struct
import os
import signal
import sqlite3
from contextlib import closing
from test_board import Server, post
from test_runtime import Client
from test_members import auth, PASSWORD
from test_talk import command
from test_telnet import Client as Telnet


def listing(c, cmd='MAIL'):
    c.send(cmd.encode() + b'\n')
    rows = []
    while True:
        line = c.line()
        rows.append(line)
        if line.startswith(b'MAIL END NEXT '):
            return rows


def send(c, target, title, body):
    command(c, 'MAIL SEND ' + target + ' ' + title, b'MAIL EDIT ')
    c.send(body.encode() + b'\n.\n')
    return int(c.line().split()[-1])


def read(c, n):
    c.send(('MAIL READ ' + str(n) + '\n').encode())
    rows = []
    while True:
        line = c.line()
        rows.append(line)
        if line == b'MAIL END' or line.startswith(b'MAIL ERROR'):
            return b'\n'.join(rows)


def mail_checksum(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def check_mail_records(raw):
    """Check records emitted by the live writer before restart or compaction."""
    assert raw[:8] == b'LNMAIL01'
    tags = set()
    offset = 8
    sequence = 0
    while offset < len(raw):
        sequence += 1
        tag = raw[offset]
        tags.add(tag)
        assert struct.unpack_from('<I', raw, offset + 4)[0] == sequence
        assert raw[offset + 3] == 0
        title, body = struct.unpack_from('<II', raw, offset + 28)
        assert title <= 80 and body <= 262144
        if tag in b'ux':
            attachments = raw[offset + 2]
            assert 2 <= attachments <= 16
        else:
            assert raw[offset + 2] == 0
            attachments = int(tag in b'tv')
        size = 128 + body + 4 * attachments if tag in b'sgwtxuv' else 1152
        row = raw[offset : offset + size]
        assert len(row) == size
        assert mail_checksum(row[:-4]) == struct.unpack_from('<I', row, size - 4)[0]
        if tag in b'RDC':
            assert not any(row[16:-4])
        else:
            assert tag in b'SGWsgwtxuv'
            assert not any(row[44 + title : 124])
            assert body <= size - 128
            if attachments:
                ids = struct.unpack_from(f'<{attachments}I', row, 124 + body)
                assert len(set(ids)) == attachments
                assert all(1 <= ident <= 0x7FFFFFFE for ident in ids)
            assert not any(row[124 + body + 4 * attachments : -4])
            if body:
                assert row[124 : 124 + body].endswith(b'\r\n')
            else:
                assert tag in b'Wvx'
        offset += size
    return tags


def check_recipient_privacy(alice, bob, carol):
    message_id = send(alice, 'bob', '秘密の題名', '秘密の本文')
    assert message_id == 1
    assert b'READ 0' in read(alice, message_id)
    assert not any(b'MAIL ROW' in row for row in listing(carol))
    assert read(carol, message_id) == b'MAIL ERROR unavailable'
    command(carol, 'MAIL REPLY 1', b'MAIL ERROR unavailable')
    command(carol, 'MAIL DELETE 1', b'MAIL DELETE CONFIRM')
    command(carol, 'Y', b'MAIL ERROR unavailable')
    rows = listing(bob)
    assert b'UNREAD 1' in rows[0]
    assert b'UNREAD 0' in listing(carol)[0]
    assert b'UNREAD 1' in listing(bob)[0]
    assert '秘密の本文'.encode() in read(bob, message_id)
    assert b'UNREAD 0' in listing(bob)[0]
    assert b'READ 1' in read(alice, message_id)


def check_reply_and_deletion(alice, bob):
    command(alice, 'MAIL REPLY 1', b'MAIL ERROR unavailable')
    command(bob, 'MAIL REPLY 1', b'MAIL EDIT ')
    bob.send('返信内容\n.\n'.encode())
    bob.expect(b'MAIL SENT 2')
    assert b'REPLY 1' in read(alice, 2)
    command(alice, 'MAIL DELETE 2', b'MAIL DELETE CONFIRM')
    command(alice, 'N', b'CANCELLED')
    assert b'MAIL ITEM 2' in read(alice, 2)
    command(bob, 'MAIL DELETE 2', b'MAIL DELETE CONFIRM')
    command(bob, 'Y', b'MAIL DELETED 2')
    assert b'ERROR unavailable' in read(alice, 2)


def check_cancel_and_paging(alice, bob):
    command(alice, 'MAIL SEND missing nope', b'MAIL ERROR unavailable')
    command(alice, 'MAIL SEND bob no-leak', b'MAIL EDIT ')
    command(alice, '/CANCEL', b'CANCELLED')
    command(alice, '0', b'MAIL CLOSED')
    assert post(alice, 'public', 'public body') == 1
    for i in range(10):
        send(alice, 'bob', 'batch' + str(i), 'body')
    assert len([r for r in listing(bob) if r.startswith(b'MAIL ROW')]) == 8
    assert len([r for r in listing(bob, '+') if r.startswith(b'MAIL ROW')]) == 3


def exercise_mailbox(binary, data, members):
    server = Server(binary, data, members=members)
    clients = [Client(server.port) for _ in range(4)]
    alice, bob, carol, guest = clients
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name, True)
        command(guest, 'MAIL', b'ERR login required')
        check_recipient_privacy(alice, bob, carol)
        check_reply_and_deletion(alice, bob)
        check_cancel_and_paging(alice, bob)
    finally:
        for client in clients:
            client.close()
        server.close()


def check_admin_privacy_after_restart(binary, data, members, admins):
    admins.write_text('3\n')
    server = Server(binary, data, members=members, admins=admins)
    bob, carol = Client(server.port), Client(server.port)
    try:
        auth(bob, 'bob')
        auth(carol, 'carol')
        assert b'UNREAD 10' in listing(bob)[0]
        assert read(carol, 1) == b'MAIL ERROR unavailable'
        assert b'ERROR unavailable' in read(bob, 2)
    finally:
        bob.close()
        carol.close()
        server.close()


def check_rebuilt_indexes(binary, data, members, journal, raw):
    server = Server(binary, data, members=members)
    bob = Client(server.port)
    try:
        auth(bob, 'bob')
        assert b'UNREAD 10' in listing(bob)[0]
        assert b'READ 1' in read(bob, 1)
        assert b'ERROR unavailable' in read(bob, 2)
    finally:
        bob.close()
        server.close()
    assert journal.read_bytes() == raw


def exercise_index_recovery(binary, data, members, root, journal, raw):
    # A stale checkpoint in any one index invalidates the entire group.
    # Damage the derived unread flags only, leaving the journal untouched.
    for index in ('draft', 'attachment', 'mail'):
        with closing(sqlite3.connect(root / f'members.mail.{index}-index.sqlite')) as db:
            with db:
                db.execute('UPDATE checkpoint SET metadata=zeroblob(length(metadata))')
                assert db.total_changes == 1
        with closing(sqlite3.connect(root / 'members.mail.mail-index.sqlite')) as db:
            with db:
                db.execute('DELETE FROM mail_flags')
                assert db.total_changes > 0
        check_rebuilt_indexes(binary, data, members, journal, raw)


def reject_invalid_records(binary, data, members, journal, raw, invalid_rows, invalid_fields):
    for damaged in invalid_rows + invalid_fields:
        journal.write_bytes(damaged)
        r = subprocess.run(
            [binary, '0', str(data), str(members)], capture_output=True, timeout=10
        )
        assert r.returncode and journal.read_bytes() == damaged
    journal.write_bytes(raw)


def check_damaged_journals(binary, data, members, journal, raw):
    def changed_row(offset, field, data):
        # All rows in this fixture use the original fixed-size mail record.
        changed = bytearray(raw)
        changed[offset + field : offset + field + len(data)] = data
        checksum = mail_checksum(changed[offset : offset + 1148])
        struct.pack_into('<I', changed, offset + 1148, checksum)
        return changed

    bad = changed_row(8, 20, struct.pack('<I', 999))
    read_offset = next(pos for pos in range(8, len(raw), 1152) if raw[pos] == ord('R'))
    body_size = struct.unpack_from('<I', raw, 8 + 32)[0]

    # Repack the first message with an inline list. Keep the checksum
    # valid so replay must inspect the file IDs themselves.
    def attached_row(first, second):
        row = bytearray(raw[8 : 8 + 124 + body_size])
        assert row[0] == ord('S')
        row[0] = ord('u')
        row[2] = 2
        row.extend(struct.pack('<II', first, second))
        return raw[:8] + row + struct.pack('<I', mail_checksum(row))

    invalid_fields = [
        changed_row(8, 3, b'!'),
        changed_row(8, 12, struct.pack('<I', 2)),
        changed_row(8, 36, struct.pack('<Q', 253402300800)),
        attached_row(1, 0),
        attached_row(1, 1),
        attached_row(1, 0x7FFFFFFF),
        changed_row(read_offset, 1147, b'!'),
        changed_row(8, 123, b'!'),
        changed_row(8, 124 + body_size, b'!'),
        changed_row(8, 124, b'\0'),
        changed_row(8, 124 + body_size - 1, b'!'),
    ]
    reply = next(
        pos
        for pos in range(8, len(raw), 1152)
        if raw[pos] == ord('S') and struct.unpack_from('<I', raw, pos + 8)[0] == 2
    )
    assert struct.unpack_from('<III', raw, reply + 16) == (2, 1, 1)
    # Carol exists but did not send the parent. Stop here to isolate reply validation.
    misdirected = changed_row(reply, 20, struct.pack('<I', 3))[: reply + 1152]
    checksum_error = bytearray(raw)
    checksum_error[-1] ^= 1
    excessive = raw[:8] + b'u\0\xff' + raw[11:]
    invalid_rows = [bad, misdirected, raw[:-1], raw[:11], checksum_error, excessive]
    reject_invalid_records(binary, data, members, journal, raw, invalid_rows, invalid_fields)


def check_partial_write(binary, data, members, journal, raw):
    import fault_io as resource

    limit = len(raw) + 100

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    server = Server(
        binary, data, members=members, preexec_fn=size_limit, options=["--user-log", "-"]
    )
    alice = Client(server.port)
    try:
        auth(alice, 'alice')
        command(alice, 'MAIL SEND bob fail', b'MAIL EDIT ')
        alice.send(b'failed-body\n.\n')
        alice.expect(b'MAIL ERROR storage')
    finally:
        alice.close()
        server.close()
    assert journal.stat().st_size == limit
    journal.write_bytes(raw)


def check_interactive_mail(binary, data, members):
    server = Server(binary, data, members=members, menu=True, telnet=True, language='en')
    alice = Telnet(server.port)
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        assert b'Unread mail:' in alice.cmd(PASSWORD)
        alice.cmd('MAIL', b'0 exit)> ')
        alice.cmd('E', b'abort)> ')
        alice.cmd('bob', b'abort)> ')
        alice.cmd('interactive', b'> ')
        alice.cmd('hello', b'> ')
        assert b'saved and sent' in alice.cmd('.', b'0 exit)> ')
        alice.cmd('LANG ja', '0終了)> '.encode())
        assert 'メール一覧'.encode() in alice.cmd('L', '0終了)> '.encode())
        alice.cmd('0')
    finally:
        alice.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='mail-') as directory:
        root = pathlib.Path(directory)
        data = root / 'bbs'
        members = root / 'members'
        admins = root / 'admins'
        exercise_mailbox(binary, data, members)
        check_admin_privacy_after_restart(binary, data, members, admins)
        journal = root / 'members.mail'
        raw = journal.read_bytes()
        assert set(b'SRD') <= check_mail_records(raw)
        exercise_index_recovery(binary, data, members, root, journal, raw)

        check_damaged_journals(binary, data, members, journal, raw)
        if os.name == 'posix':
            check_partial_write(binary, data, members, journal, raw)
        check_interactive_mail(binary, data, members)
    print(
        'PASS: private mail send/read/recipient-only read flag/reply/delete confirmation, no third-party or admin access, paging, restart, mismatched mail checkpoints, malformed storage and bilingual interactive mail'
    )


if __name__ == '__main__':
    run(sys.argv[1])
