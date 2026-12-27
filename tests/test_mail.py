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


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='mail-') as d:
        p = pathlib.Path(d)
        data = p / 'bbs'
        members = p / 'members'
        admins = p / 'admins'
        s = Server(binary, data, members=members)
        clients = [Client(s.port) for _ in range(4)]
        a, b, c, g = clients
        try:
            for x, name in [(a, 'alice'), (b, 'bob'), (c, 'carol')]:
                auth(x, name, True)
            command(g, 'MAIL', b'ERR login required')
            n = send(a, 'bob', '秘密の題名', '秘密の本文')
            assert n == 1
            assert b'READ 0' in read(a, n)
            assert not any(b'MAIL ROW' in row for row in listing(c))
            assert read(c, n) == b'MAIL ERROR unavailable'
            command(c, 'MAIL REPLY 1', b'MAIL ERROR unavailable')
            command(c, 'MAIL DELETE 1', b'MAIL DELETE CONFIRM')
            command(c, 'Y', b'MAIL ERROR unavailable')
            rows = listing(b)
            assert b'UNREAD 1' in rows[0]
            assert b'UNREAD 0' in listing(c)[0]
            assert b'UNREAD 1' in listing(b)[0]
            assert '秘密の本文'.encode() in read(b, n)
            assert b'UNREAD 0' in listing(b)[0]
            assert b'READ 1' in read(a, n)
            command(a, 'MAIL REPLY 1', b'MAIL ERROR unavailable')
            command(b, 'MAIL REPLY 1', b'MAIL EDIT ')
            b.send('返信内容\n.\n'.encode())
            b.expect(b'MAIL SENT 2')
            assert b'REPLY 1' in read(a, 2)
            command(a, 'MAIL DELETE 2', b'MAIL DELETE CONFIRM')
            command(a, 'N', b'CANCELLED')
            assert b'MAIL ITEM 2' in read(a, 2)
            command(b, 'MAIL DELETE 2', b'MAIL DELETE CONFIRM')
            command(b, 'Y', b'MAIL DELETED 2')
            assert b'ERROR unavailable' in read(a, 2)
            command(a, 'MAIL SEND missing nope', b'MAIL ERROR unavailable')
            command(a, 'MAIL SEND bob no-leak', b'MAIL EDIT ')
            command(a, '/CANCEL', b'CANCELLED')
            command(a, '0', b'MAIL CLOSED')
            assert post(a, 'public', 'public body') == 1
            for i in range(10):
                send(a, 'bob', 'batch' + str(i), 'body')
            assert len([r for r in listing(b) if r.startswith(b'MAIL ROW')]) == 8
            assert len([r for r in listing(b, '+') if r.startswith(b'MAIL ROW')]) == 3
        finally:
            for x in clients:
                x.close()
            s.close()
        admins.write_text('3\n')
        s = Server(binary, data, members=members, admins=admins)
        b, c = Client(s.port), Client(s.port)
        try:
            auth(b, 'bob')
            auth(c, 'carol')
            assert b'UNREAD 10' in listing(b)[0]
            assert read(c, 1) == b'MAIL ERROR unavailable'
            assert b'ERROR unavailable' in read(b, 2)
        finally:
            b.close()
            c.close()
            s.close()
        journal = p / 'members.mail'
        raw = journal.read_bytes()
        assert set(b'SRD') <= check_mail_records(raw)
        # A stale checkpoint in any one index invalidates the entire group.
        # Damage the derived unread flags only, leaving the journal untouched.
        for index in ('draft', 'attachment', 'mail'):
            with closing(sqlite3.connect(p / f'members.mail.{index}-index.sqlite')) as db:
                with db:
                    db.execute('UPDATE checkpoint SET metadata=zeroblob(length(metadata))')
                    assert db.total_changes == 1
            with closing(sqlite3.connect(p / 'members.mail.mail-index.sqlite')) as db:
                with db:
                    db.execute('DELETE FROM mail_flags')
                    assert db.total_changes > 0
            s = Server(binary, data, members=members)
            b = Client(s.port)
            try:
                auth(b, 'bob')
                assert b'UNREAD 10' in listing(b)[0]
                assert b'READ 1' in read(b, 1)
                assert b'ERROR unavailable' in read(b, 2)
            finally:
                b.close()
                s.close()
            assert journal.read_bytes() == raw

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
        for damaged in invalid_rows + invalid_fields:
            journal.write_bytes(damaged)
            r = subprocess.run(
                [binary, '0', str(data), str(members)], capture_output=True, timeout=10
            )
            assert r.returncode and journal.read_bytes() == damaged
        journal.write_bytes(raw)
        if os.name == 'posix':
            import fault_io as resource

            limit = len(raw) + 100

            def size_limit():
                signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

            s = Server(
                binary, data, members=members, preexec_fn=size_limit, options=["--user-log", "-"]
            )
            a = Client(s.port)
            try:
                auth(a, 'alice')
                command(a, 'MAIL SEND bob fail', b'MAIL EDIT ')
                a.send(b'failed-body\n.\n')
                a.expect(b'MAIL ERROR storage')
            finally:
                a.close()
                s.close()
            assert journal.stat().st_size == limit
            journal.write_bytes(raw)
        s = Server(binary, data, members=members, menu=True, telnet=True, language='en')
        a = Telnet(s.port)
        try:
            a.until()
            a.cmd('LOGIN alice', b'> ')
            assert b'Unread mail:' in a.cmd(PASSWORD)
            a.cmd('MAIL', b'0 exit)> ')
            a.cmd('E', b'abort)> ')
            a.cmd('bob', b'abort)> ')
            a.cmd('interactive', b'> ')
            a.cmd('hello', b'> ')
            assert b'saved and sent' in a.cmd('.', b'0 exit)> ')
            a.cmd('LANG ja', '0終了)> '.encode())
            assert 'メール一覧'.encode() in a.cmd('L', '0終了)> '.encode())
            a.cmd('0')
        finally:
            a.close()
            s.close()
    print(
        'PASS: private mail send/read/recipient-only read flag/reply/delete confirmation, no third-party or admin access, paging, restart, mismatched mail checkpoints, malformed storage and bilingual interactive mail'
    )


if __name__ == '__main__':
    run(sys.argv[1])
