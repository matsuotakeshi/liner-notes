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


def prepare_profile_members(binary, board, members, admins, directory):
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
    extras = directory / 'board.extras'
    assert extras.read_bytes() == b'RTEXTRA1'
    extras.write_bytes(legacy_profile())
    return extras


def login_participants(admin, owner, viewer):
    for client, name in ((admin, 'admin'), (owner, 'author'), (viewer, 'viewer')):
        auth(client, name)


def check_old_fields(admin, owner, viewer, guest):
    assert cmd(guest, 'PROFILEID 2') == b'ERR login required'
    assert cmd(guest, 'PROFILES secret') == b'ERR login required'
    before = profile(viewer, 'PROFILEID 2')
    assert b'CONTACT old-contact' in before and b'OCCUPATION old-job' in before
    assert cmd(owner, 'PROFILEVIS CONTACT PRIVATE') == b'PROFILE SAVED'
    assert cmd(owner, 'OCCUPATION') == b'PROFILE SAVED'
    check_legacy_visibility(admin, owner, viewer)


def set_machine_modes(admin, owner, viewer):
    assert cmd(owner, 'PROFILESET MACHINE unit-first') == b'PROFILE SAVED'
    assert cmd(owner, 'PROFILEVIS MACHINE MEMBERS') == b'PROFILE SAVED'
    assert b'MACHINE unit-first' in profile(viewer, 'PROFILEID 2')
    assert cmd(viewer, 'PROFILEVIS MACHINE MEMBERS') == b'PROFILE SAVED'
    assert cmd(viewer, 'PROFILESET MACHINE unit-public') == b'PROFILE SAVED'
    assert cmd(owner, 'PROFILEVIS MACHINE PRIVATE') == b'PROFILE SAVED'
    assert cmd(admin, 'MEMBERPROFILE 2 MACHINE unit-private') == b'PROFILE SAVED'
    check_machine_visibility(admin, owner, viewer)


def check_edit_actions(admin, owner, members):
    for user in range(1, 13):
        assert cmd(admin, f'MEMBERPROFILE {user} LOCATION shared needle') == b'PROFILE SAVED'
    journal = pathlib.Path(str(members) + '.profile')
    start = journal.stat().st_size
    assert cmd(owner, 'PROFILEVIS LOCATION PRIVATE') == b'PROFILE SAVED'
    assert cmd(admin, 'MEMBERPROFILE 2 REALNAME secret-person') == b'PROFILE SAVED'
    assert cmd(admin, 'MEMBERPROFILE 2 BIRTHDAY 2000-01-02') == b'PROFILE SAVED'
    assert cmd(owner, 'PROFILEVIS BIRTHDAY MONTHDAY') == b'PROFILE SAVED'
    admin_edit = [(b'I', 1, 2), (b'J', 1, 2), (b'E', 1, 2)]
    own_mode = [(b'V', 2, 2)]
    assert profile_actions(journal, start) == own_mode + admin_edit * 2 + own_mode
    return journal


def check_private_fields(admin, owner, viewer):
    visible = profile(viewer, 'PROFILE author')
    assert visible[0] == b'PROFILE 2 author'
    assert b'BIRTHDAY 01-02' in visible
    assert not any(
        b'secret-person' in line or b'2000-01-02' in line or b'shared needle' in line
        for line in visible
    )
    assert b'REALNAME secret-person' in profile(owner, 'PROFILE')
    assert b'REALNAME secret-person' in profile(admin, 'PROFILEID 2')
    assert cmd(viewer, 'PROFILE Author') == b'ERR profile unavailable'
    assert cmd(viewer, 'PROFILE missing') == b'ERR profile unavailable'
    assert not identifiers(rows(viewer, 'PROFILES secret-person'))
    assert not identifiers(rows(viewer, 'PROFILEFIND REALNAME secret-person'))
    assert not identifiers(rows(viewer, 'PROFILEFIND BIRTHDAY 2000'))
    assert identifiers(rows(viewer, 'PROFILEFIND BIRTHDAY 01-02')) == [2]


def check_filtered_pages(admin, viewer):
    first = rows(viewer, 'PROFILEFIND LOCATION needle')
    assert identifiers(first) == [1, 3, 4, 5, 6, 7, 8, 9], first
    cursor = int(first[-1].split()[-1])
    assert cursor == 10
    # Retain the field filter; another field matching is not sufficient.
    assert cmd(admin, 'MEMBERPROFILE 10 LOCATION different') == b'PROFILE SAVED'
    assert cmd(admin, 'MEMBERPROFILE 10 INTERESTS needle') == b'PROFILE SAVED'
    second = rows(viewer, f'PROFILESFROM {cursor} needle')
    assert identifiers(second) == [11, 12] and second[-1] == b'END NEXT 0', second
    assert 10 in identifiers(rows(viewer, 'PROFILES needle')) or 10 in identifiers(
        rows(viewer, 'PROFILESFROM 10 needle')
    )
    assert cmd(admin, 'GROUP 4 100').startswith(b'RIGHTS 4 ')
    assert cmd(admin, 'GROUP 12 100').startswith(b'RIGHTS 12 ')
    assert identifiers(rows(viewer, 'PROFILEFIND GROUP 100')) == [4, 12]


def check_rejected_edits(admin, owner, viewer, journal):
    size = journal.stat().st_size
    assert cmd(viewer, 'MEMBERPROFILE 2 REALNAME forged') == b'ERR profile permission or value'
    assert (
        cmd(admin, 'MEMBERPROFILE 9999 REALNAME missing') == b'ERR profile permission or value'
    )
    assert (
        cmd(admin, 'MEMBERPROFILE 2 BIRTHDAY 1900-02-29') == b'ERR profile permission or value'
    )
    assert journal.stat().st_size == size
    assert b'REALNAME secret-person' in profile(owner, 'PROFILE')
    return size


def check_long_biography(owner, viewer, journal, size):
    lines = [f'Line {i} mixed case' for i in range(24)]
    # Force several journal fragments, including multi-byte characters.
    lines.extend(f'Part {i} ' + '語' * 48 for i in range(36))
    assert cmd(owner, 'BIOEDIT') == b'DOCUMENT EDIT'
    for line in lines:
        owner.send((line + '\n').encode())
    assert cmd(owner, '/save') == b'PROFILE SAVED'
    actions = profile_actions(journal, size)
    assert actions[0] == (b'I', 2, 2) and actions[-1] == (b'E', 2, 2)
    assert len(actions) >= 4 and all(row == (b'J', 2, 2) for row in actions[1:-1])
    expected = ('\r\n'.join(lines) + '\r\n').encode()
    data = profile(viewer, 'PROFILEID 2')
    marker = data.index(f'PROFILEBODY {len(expected)}'.encode())
    assert data[marker + 1 : marker + 1 + len(lines)] == [line.encode() for line in lines]
    return lines, expected


def check_suspended_profile(admin, viewer):
    assert cmd(admin, 'SUSPEND 2') == b'SUSPENDED 2'
    assert cmd(viewer, 'PROFILE author') == b'ERR profile unavailable'
    assert not identifiers(rows(viewer, 'PROFILES author'))
    assert cmd(admin, 'RESUME 2') == b'RESUMED 2'


def check_live_profiles(binary, board, options, members):
    server = Server(binary, board, **options)
    admin, owner, viewer, guest = [Client(server.port) for _ in range(4)]
    try:
        login_participants(admin, owner, viewer)
        check_old_fields(admin, owner, viewer, guest)
        set_machine_modes(admin, owner, viewer)
        journal = check_edit_actions(admin, owner, members)
        check_private_fields(admin, owner, viewer)
        check_filtered_pages(admin, viewer)
        size = check_rejected_edits(admin, owner, viewer, journal)
        lines, expected = check_long_biography(owner, viewer, journal, size)
        check_suspended_profile(admin, viewer)
    finally:
        for client in (admin, owner, viewer, guest):
            client.close()
        server.close()
    return lines, expected


def check_profile_replay(binary, board, options, extras, lines, expected):
    server = Server(binary, board, **options)
    admin, owner, viewer = [Client(server.port) for _ in range(3)]
    try:
        login_participants(admin, owner, viewer)
        assert b'REALNAME secret-person' in profile(owner, 'PROFILE')
        check_legacy_visibility(admin, owner, viewer)
        check_machine_visibility(admin, owner, viewer)
        assert extras.read_bytes() == legacy_profile()
        assert b'BIRTHDAY 2000-01-02' in profile(admin, 'PROFILE author')
        data = profile(viewer, 'PROFILEID 2')
        assert b'BIRTHDAY 01-02' in data and b'Line 23 mixed case' in data
        marker = data.index(f'PROFILEBODY {len(expected)}'.encode())
        assert data[marker + 1 : marker + 1 + len(lines)] == [line.encode() for line in lines]
        assert not any(b'secret-person' in line for line in data)
        assert identifiers(rows(viewer, 'PROFILEFIND GROUP 100')) == [4, 12]
        assert cmd(admin, 'MEMBERPROFILE 2 REALNAME after-restart') == b'PROFILE SAVED'
        assert b'REALNAME after-restart' in profile(owner, 'PROFILE')
        assert not identifiers(rows(viewer, 'PROFILES after-restart'))
    finally:
        for client in (admin, owner, viewer):
            client.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='profile-service-') as tmp:
        directory = pathlib.Path(tmp)
        board, members, admins = directory / 'board', directory / 'members', directory / 'admins'
        extras = prepare_profile_members(binary, board, members, admins, directory)
        options = dict(members=members, admins=admins)
        lines, expected = check_live_profiles(binary, board, options, members)
        check_profile_replay(binary, board, options, extras, lines, expected)
    print('PASS profile fields: alternating owners, visibility changes and search on restart')
    print('PASS profile service: privacy, retained paging, admin edits, long BIO and restart')


if __name__ == '__main__':
    run(sys.argv[1])
