"""Real profile service boundaries: visibility, paging, admin edits and restart."""

import pathlib
import struct
import sys
import tempfile

from test_board import Server
from test_content_audit import checksum
from test_runtime import Client
from test_members import auth
from test_stage58 import cmd, rows


def profile(client, command):
    return rows(client, command, b'END PROFILE')


def identifiers(lines):
    return [int(line.split()[0]) for line in lines if line[:1].isdigit()]


def profile_actions(journal, start):
    """Read only the operation and identity fields of newly committed records."""
    data = journal.read_bytes()
    assert data.startswith(b'LNPROF01') and start >= 8
    assert (start - 8) % 4096 == 0 and (len(data) - start) % 4096 == 0
    return [struct.unpack_from('<c7xII', data, pos) for pos in range(start, len(data), 4096)]


def legacy_profile():
    """Seed two original public fields for member 2 before any profile edits."""
    data = bytearray(b'RTEXTRA1')
    for number, (key, value) in enumerate([(b'K', b'old-contact'), (b'O', b'old-job')], 1):
        row = bytearray(512)
        struct.pack_into('<c3xIIII', row, 0, key, number, 2, 2, len(value))
        row[20 : 20 + len(value)] = value
        checksum(row)
        data.extend(row)
    return data


def check_legacy_visibility(admin, owner, viewer):
    """Only a missing value falls back to the old journal, even after replay."""
    for client in (admin, owner):
        data = profile(client, 'PROFILEID 2')
        assert b'CONTACT old-contact' in data and b'OCCUPATION ' in data
    data = profile(viewer, 'PROFILEID 2')
    assert b'CONTACT ' in data and b'OCCUPATION ' in data
    assert not identifiers(rows(viewer, 'PROFILEFIND CONTACT old-contact'))
    assert not identifiers(rows(owner, 'PROFILEFIND OCCUPATION old-job'))


def check_machine_visibility(admin, owner, viewer):
    """The same field must respect each owner's last mode, including during search."""
    for client in (owner, admin):
        assert b'MACHINE unit-private' in profile(client, 'PROFILEID 2')
    assert b'MACHINE unit-public' in profile(owner, 'PROFILEID 3')
    assert not any(row.startswith(b'MACHINE ') for row in profile(viewer, 'PROFILEID 2'))
    assert identifiers(rows(viewer, 'PROFILEFIND MACHINE unit-')) == [3]
    assert identifiers(rows(owner, 'PROFILEFIND MACHINE unit-')) == [2, 3]


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='profile-service-') as tmp:
        p = pathlib.Path(tmp)
        board, members, admins = p / 'board', p / 'members', p / 'admins'
        server = Server(binary, board, members=members)
        try:
            for name in ('admin', 'author', 'viewer', *(f'user{i}' for i in range(9))):
                client = Client(server.port)
                try:
                    auth(client, name, True)
                finally:
                    client.close()
        finally:
            server.close()
        admins.write_text('1\n')
        extras = p / 'board.extras'
        assert extras.read_bytes() == b'RTEXTRA1'
        extras.write_bytes(legacy_profile())
        options = dict(members=members, admins=admins)
        server = Server(binary, board, **options)
        a, c, v, guest = [Client(server.port) for _ in range(4)]
        try:
            for client, name in ((a, 'admin'), (c, 'author'), (v, 'viewer')):
                auth(client, name)
            assert cmd(guest, 'PROFILEID 2') == b'ERR login required'
            assert cmd(guest, 'PROFILES secret') == b'ERR login required'
            before = profile(v, 'PROFILEID 2')
            assert b'CONTACT old-contact' in before and b'OCCUPATION old-job' in before
            assert cmd(c, 'PROFILEVIS CONTACT PRIVATE') == b'PROFILE SAVED'
            assert cmd(c, 'OCCUPATION') == b'PROFILE SAVED'
            check_legacy_visibility(a, c, v)
            assert cmd(c, 'PROFILESET MACHINE unit-first') == b'PROFILE SAVED'
            assert cmd(c, 'PROFILEVIS MACHINE MEMBERS') == b'PROFILE SAVED'
            assert b'MACHINE unit-first' in profile(v, 'PROFILEID 2')
            assert cmd(v, 'PROFILEVIS MACHINE MEMBERS') == b'PROFILE SAVED'
            assert cmd(v, 'PROFILESET MACHINE unit-public') == b'PROFILE SAVED'
            assert cmd(c, 'PROFILEVIS MACHINE PRIVATE') == b'PROFILE SAVED'
            assert cmd(a, 'MEMBERPROFILE 2 MACHINE unit-private') == b'PROFILE SAVED'
            check_machine_visibility(a, c, v)
            for user in range(1, 13):
                assert cmd(a, f'MEMBERPROFILE {user} LOCATION shared needle') == b'PROFILE SAVED'
            journal = pathlib.Path(str(members) + '.profile')
            start = journal.stat().st_size
            assert cmd(c, 'PROFILEVIS LOCATION PRIVATE') == b'PROFILE SAVED'
            assert cmd(a, 'MEMBERPROFILE 2 REALNAME secret-person') == b'PROFILE SAVED'
            assert cmd(a, 'MEMBERPROFILE 2 BIRTHDAY 2000-01-02') == b'PROFILE SAVED'
            assert cmd(c, 'PROFILEVIS BIRTHDAY MONTHDAY') == b'PROFILE SAVED'
            admin_edit = [(b'I', 1, 2), (b'J', 1, 2), (b'E', 1, 2)]
            own_mode = [(b'V', 2, 2)]
            assert profile_actions(journal, start) == own_mode + admin_edit * 2 + own_mode
            visible = profile(v, 'PROFILE author')
            assert visible[0] == b'PROFILE 2 author'
            assert b'BIRTHDAY 01-02' in visible
            assert not any(
                b'secret-person' in line or b'2000-01-02' in line or b'shared needle' in line
                for line in visible
            )
            assert b'REALNAME secret-person' in profile(c, 'PROFILE')
            assert b'REALNAME secret-person' in profile(a, 'PROFILEID 2')
            assert cmd(v, 'PROFILE Author') == b'ERR profile unavailable'
            assert cmd(v, 'PROFILE missing') == b'ERR profile unavailable'
            assert not identifiers(rows(v, 'PROFILES secret-person'))
            assert not identifiers(rows(v, 'PROFILEFIND REALNAME secret-person'))
            assert not identifiers(rows(v, 'PROFILEFIND BIRTHDAY 2000'))
            assert identifiers(rows(v, 'PROFILEFIND BIRTHDAY 01-02')) == [2]
            first = rows(v, 'PROFILEFIND LOCATION needle')
            assert identifiers(first) == [1, 3, 4, 5, 6, 7, 8, 9], first
            cursor = int(first[-1].split()[-1])
            assert cursor == 10
            # Retain the field filter; another field matching is not sufficient.
            assert cmd(a, 'MEMBERPROFILE 10 LOCATION different') == b'PROFILE SAVED'
            assert cmd(a, 'MEMBERPROFILE 10 INTERESTS needle') == b'PROFILE SAVED'
            second = rows(v, f'PROFILESFROM {cursor} needle')
            assert identifiers(second) == [11, 12] and second[-1] == b'END NEXT 0', second
            assert 10 in identifiers(rows(v, 'PROFILES needle')) or 10 in identifiers(
                rows(v, 'PROFILESFROM 10 needle')
            )
            assert cmd(a, 'GROUP 4 100').startswith(b'RIGHTS 4 ')
            assert cmd(a, 'GROUP 12 100').startswith(b'RIGHTS 12 ')
            assert identifiers(rows(v, 'PROFILEFIND GROUP 100')) == [4, 12]
            size = journal.stat().st_size
            assert cmd(v, 'MEMBERPROFILE 2 REALNAME forged') == b'ERR profile permission or value'
            assert (
                cmd(a, 'MEMBERPROFILE 9999 REALNAME missing') == b'ERR profile permission or value'
            )
            assert (
                cmd(a, 'MEMBERPROFILE 2 BIRTHDAY 1900-02-29') == b'ERR profile permission or value'
            )
            assert journal.stat().st_size == size
            assert b'REALNAME secret-person' in profile(c, 'PROFILE')
            lines = [f'Line {i} mixed case' for i in range(24)]
            # Force several journal fragments, including multi-byte characters.
            lines.extend(f'Part {i} ' + '語' * 48 for i in range(36))
            assert cmd(c, 'BIOEDIT') == b'DOCUMENT EDIT'
            for line in lines:
                c.send((line + '\n').encode())
            assert cmd(c, '/save') == b'PROFILE SAVED'
            actions = profile_actions(journal, size)
            assert actions[0] == (b'I', 2, 2) and actions[-1] == (b'E', 2, 2)
            assert len(actions) >= 4 and all(row == (b'J', 2, 2) for row in actions[1:-1])
            expected = ('\r\n'.join(lines) + '\r\n').encode()
            data = profile(v, 'PROFILEID 2')
            marker = data.index(f'PROFILEBODY {len(expected)}'.encode())
            assert data[marker + 1 : marker + 1 + len(lines)] == [line.encode() for line in lines]
            assert cmd(a, 'SUSPEND 2') == b'SUSPENDED 2'
            assert cmd(v, 'PROFILE author') == b'ERR profile unavailable'
            assert not identifiers(rows(v, 'PROFILES author'))
            assert cmd(a, 'RESUME 2') == b'RESUMED 2'
        finally:
            for client in (a, c, v, guest):
                client.close()
            server.close()
        server = Server(binary, board, **options)
        a, c, v = [Client(server.port) for _ in range(3)]
        try:
            for client, name in ((a, 'admin'), (c, 'author'), (v, 'viewer')):
                auth(client, name)
            assert b'REALNAME secret-person' in profile(c, 'PROFILE')
            check_legacy_visibility(a, c, v)
            check_machine_visibility(a, c, v)
            assert extras.read_bytes() == legacy_profile()
            assert b'BIRTHDAY 2000-01-02' in profile(a, 'PROFILE author')
            data = profile(v, 'PROFILEID 2')
            assert b'BIRTHDAY 01-02' in data and b'Line 23 mixed case' in data
            marker = data.index(f'PROFILEBODY {len(expected)}'.encode())
            assert data[marker + 1 : marker + 1 + len(lines)] == [line.encode() for line in lines]
            assert not any(b'secret-person' in line for line in data)
            assert identifiers(rows(v, 'PROFILEFIND GROUP 100')) == [4, 12]
            assert cmd(a, 'MEMBERPROFILE 2 REALNAME after-restart') == b'PROFILE SAVED'
            assert b'REALNAME after-restart' in profile(c, 'PROFILE')
            assert not identifiers(rows(v, 'PROFILES after-restart'))
        finally:
            for client in (a, c, v):
                client.close()
            server.close()
    print('PASS profile fields: alternating owners, visibility changes and search on restart')
    print('PASS profile service: privacy, retained paging, admin edits, long BIO and restart')


if __name__ == '__main__':
    run(sys.argv[1])
