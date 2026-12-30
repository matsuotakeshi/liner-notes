import pathlib
import tempfile
import sys
import subprocess
import os
import signal
import struct
from contextlib import closing
from test_board import Server, post
from test_notes import page
from test_runtime import Client
from test_members import auth, PASSWORD


def cmd(c, text, prefix):
    c.send((text + '\n').encode())
    row = c.line()
    assert row.startswith(prefix), (text, row, prefix)
    return row


def check_rights(client, command, expected):
    reply = cmd(client, command, b'RIGHTS ')
    assert reply == expected, (command, reply, expected)


def application_pages(binary, root):
    """The next applicant can differ from the next allocated member."""
    data, users, admins = root / 'board', root / 'users', root / 'admins'
    with closing(Server(binary, data, members=users)) as server:
        with closing(Client(server.port)) as admin:
            auth(admin, 'operator', True)
    admins.write_text('1\n')
    options = ['--registration', 'approval']
    with closing(Server(binary, data, members=users, admins=admins, options=options)) as server:
        for number in range(2, 12):
            with closing(Client(server.port)) as client:
                cmd(client, f'REGISTER applicant{number}', b'PASSWORD')
                cmd(client, PASSWORD, b'APPLICATION SAVED')
        with closing(Client(server.port)) as admin:
            auth(admin, 'operator')
            cmd(admin, 'APPROVE 10', b'RIGHTS 10 ')
            header, rows, cursor = page(admin, 'APPLICATIONS')
            assert header == b'APPLICATIONS' and cursor == 11
            assert rows == [f'APPLICATION {n} applicant{n}'.encode() for n in range(2, 10)]
            assert page(admin, f'APPLICATIONS {cursor}') == (
                b'APPLICATIONS',
                [b'APPLICATION 11 applicant11'],
                0,
            )
            assert page(admin, 'MEMBERS 10') == (
                b'MEMBERS',
                [b'MEMBER 10 applicant10 active', b'MEMBER 11 applicant11 pending'],
                0,
            )
            cmd(admin, 'APPROVE 11', b'RIGHTS 11 ')
            assert page(admin, 'APPLICATIONS') == (header, rows, 0)
        with closing(Client(server.port)) as member:
            auth(member, 'applicant10')
            cmd(member, 'APPLICATIONS 11', b'ERR admin required')
            cmd(member, 'MEMBERS 10', b'ERR admin required')


def check_initial_rights(binary, data, users):
    bbs = Server(binary, data, members=users)
    alice = Client(bbs.port)
    bob = Client(bbs.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        cmd(bob, 'RIGHTS', b'RIGHTS 2 LEVEL 2 GROUPS - STATUS active')
        cmd(bob, 'LEVEL 2 5', b'ERR admin required')
        cmd(bob, 'RIGHTS 1', b'ERR admin required')
    finally:
        alice.close()
        bob.close()
        bbs.close()


def check_group_boundaries(alice, users):
    for group, groups in [(33, '1,32,33'), (100, '1,32,33,100')]:
        expected = f'RIGHTS 2 LEVEL 4 GROUPS {groups} STATUS active'.encode()
        check_rights(alice, f'GROUP 2 {group}', expected)
        stored_size = users.stat().st_size
        check_rights(alice, f'GROUP 2 {group}', expected)
        assert users.stat().st_size == stored_size
        check_rights(alice, 'RIGHTS 2', expected)
    for invalid in ('LEVEL 2 00', 'GROUP 2 0', 'UNGROUP 2 101', 'RIGHTS 2 3'):
        cmd(alice, invalid, b'ERR rights syntax')
    for invalid in ('DELETEUSER 2 CONFIRM EXTRA', 'RETIRE CONFIRM EXTRA'):
        cmd(alice, invalid, b'ERR command')
    assert users.stat().st_size == stored_size
    check_rights(alice, 'RIGHTS 2', expected)
    cmd(alice, 'LEVEL 2 3', b'RIGHTS 2 LEVEL 3 GROUPS 1,32,33,100')
    cmd(alice, 'LEVEL 2 4', b'RIGHTS 2 LEVEL 4 GROUPS 1,32,33,100')
    for group, groups in [(33, '1,32,100'), (100, '1,32')]:
        expected = f'RIGHTS 2 LEVEL 4 GROUPS {groups} STATUS active'.encode()
        check_rights(alice, f'UNGROUP 2 {group}', expected)
        check_rights(alice, 'RIGHTS 2', expected)


def check_invalid_rights(alice):
    for command in [
        'LEVEL 2 6',
        'GROUP 2 0',
        'GROUP 2 101',
        'LEVEL 2 -1',
        'LEVEL 0 5',
        'APPROVE 0',
        'RIGHTS 2 junk',
    ]:
        cmd(alice, command, b'ERR')


def check_live_rights(server, users):
    bbs = server()
    alice = Client(bbs.port)
    bob = Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        cmd(bob, 'BOARD 2', b'ERR board unavailable')
        cmd(bob, 'BOARD 5', b'BOARD 5')
        cmd(alice, 'LEVEL 2 3', b'RIGHTS 2 LEVEL 3')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'BOARD 2', b'ERR board unavailable')
        cmd(alice, 'GROUP 2 1', b'RIGHTS 2 LEVEL 3 GROUPS 1')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'BOARD 2', b'BOARD 2')
        cmd(bob, 'POST denied', b'ERR posting denied')
        same_level_size = users.stat().st_size
        cmd(alice, 'LEVEL 2 3', b'RIGHTS 2 LEVEL 3 GROUPS 1')
        assert users.stat().st_size == same_level_size
        cmd(bob, 'RIGHTS', b'RIGHTS 2 LEVEL 3 GROUPS 1')  # no-op keeps the live session

        cmd(alice, 'LEVEL 2 4', b'RIGHTS 2 LEVEL 4')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'BOARD 2', b'BOARD 2')
        article = post(bob, 'private', 'private text')
        cmd(alice, 'GROUP 2 32', b'RIGHTS 2 LEVEL 4 GROUPS 1,32')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'BOARD 4', b'BOARD 4')
        check_group_boundaries(alice, users)
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')

        cmd(alice, 'UNGROUP 2 1', b'RIGHTS 2 LEVEL 4 GROUPS 32')
        assert b'ERR session revoked' in bob.line()
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'BOARD 2', b'ERR board unavailable')
        cmd(bob, 'BOARD 3', b'ERR board unavailable')
        cmd(bob, f'READ {article}', b'ERR no article')
        cmd(alice, 'LEVEL 2 0', b'RIGHTS 2 LEVEL 0')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'BOARD 5', b'BOARD 5')
        check_invalid_rights(alice)
        cmd(alice, 'LEVEL 2 5', b'RIGHTS 2 LEVEL 5')
        bob.close()
        bob = Client(bbs.port)
        auth(bob, 'bob')
        cmd(bob, 'LEVEL 2 1', b'ERR admin required')
    finally:
        alice.close()
        bob.close()
        bbs.close()


def check_approval(server, users):
    bbs = server(['--registration', 'approval'])
    alice = Client(bbs.port)
    applicant = Client(bbs.port)
    try:
        auth(alice, 'alice')
        cmd(applicant, 'REGISTER charlie', b'PASSWORD')
        cmd(applicant, PASSWORD, b'APPLICATION SAVED')
        cmd(applicant, 'ACCOUNT', b'ERR login required')
        applicant.close()
        applicant = Client(bbs.port)
        cmd(applicant, 'LOGIN charlie', b'PASSWORD')
        cmd(applicant, PASSWORD, b'ERR authentication')
        cmd(alice, 'APPLICATIONS', b'APPLICATIONS')
        alice.expect(b'APPLICATION 3 charlie')
        alice.expect(b'END NEXT 0')
        cmd(applicant, 'APPLICATIONS', b'ERR login required')
        cmd(applicant, 'APPROVE 3', b'ERR login required')
        member = Client(bbs.port)
        try:
            auth(member, 'bob')
            cmd(member, 'APPLICATIONS', b'ERR admin required')
            cmd(member, 'APPROVE 3', b'ERR admin required')
        finally:
            member.close()
        for invalid in ('APPROVE 3 1', 'APPLICATIONS 0', 'APPLICATIONS 3 4'):
            cmd(alice, invalid, b'ERR rights syntax')
        cmd(alice, 'REJECT 3 EXTRA', b'ERR command')
        cmd(alice, 'DELETEAPPLICATION 3 EXTRA', b'ERR command')
        expected = b'RIGHTS 3 LEVEL 2 GROUPS - STATUS active'
        check_rights(alice, 'APPROVE 3', expected)
        check_rights(alice, 'RIGHTS 3', expected)
        applicant.close()
        applicant = Client(bbs.port)
        auth(applicant, 'charlie')
        approved_size = users.stat().st_size
        cmd(alice, 'APPROVE 3', b'ERR rights syntax')
        assert users.stat().st_size == approved_size
        cmd(alice, 'APPLICATIONS', b'APPLICATIONS')
        alice.expect(b'END NEXT 0')
        cmd(applicant, 'RIGHTS', b'RIGHTS 3 LEVEL 2 GROUPS - STATUS active')
        cmd(alice, 'RIGHTS 2', b'RIGHTS 2 LEVEL 5 GROUPS 32')
    finally:
        alice.close()
        applicant.close()
        bbs.close()


def check_disabled_services(server):
    bbs = server(
        [
            '--registration',
            'closed',
            '--disable',
            'chat',
            '--disable',
            'mail',
            '--disable',
            'vault',
        ]
    )
    alice = Client(bbs.port)
    applicant = Client(bbs.port)
    try:
        auth(alice, 'alice')
        cmd(applicant, 'REGISTER david', b'PASSWORD')
        cmd(applicant, PASSWORD, b'ERR registration closed')
        for command in [
            'CHAT',
            'TALK',
            'ONLINE',
            'MAIL',
            'FILES',
            'TRANSFER BINARY',
            'FILESTATUS 1',
        ]:
            cmd(alice, command, b'ERR feature disabled')
        post(alice, 'normal', 'board stays usable')
    finally:
        alice.close()
        applicant.close()
        bbs.close()


def check_approved_login_after_restart(server):
    bbs = server()
    applicant = Client(bbs.port)
    try:
        auth(applicant, 'charlie')
        cmd(applicant, 'RIGHTS', b'RIGHTS 3 LEVEL 2 GROUPS - STATUS active')
    finally:
        applicant.close()
        bbs.close()


def check_rights_menus(binary, data, users, admins, catalog):
    from test_ui import Menu

    for language in ['ja', 'en']:
        bbs = Server(
            binary,
            data,
            members=users,
            admins=admins,
            catalog=catalog,
            menu=True,
            language=language,
            options=['--registration', 'approval', '--disable', 'chat', '--disable', 'mail'],
        )
        alice = Menu(bbs.port)
        applicant = Menu(bbs.port)
        try:
            alice.until()
            applicant.until()
            alice.cmd('LOGIN alice', '> ')
            alice.cmd(PASSWORD)
            assert ('レベル' if language == 'ja' else 'level') in alice.cmd('RIGHTS')
            for command in ['CHAT', 'MAIL']:
                assert ('無効' if language == 'ja' else 'disabled') in alice.cmd(command)
            applicant.cmd('REGISTER pending' + language, '> ')
            assert ('承認' if language == 'ja' else 'approval') in applicant.cmd(PASSWORD)
            assert ('登録申請' if language == 'ja' else 'Pending applications') in alice.cmd(
                'APPLICATIONS'
            )
            assert 'LEVEL' in alice.cmd('HELP ADMINMEMBERS')
        finally:
            alice.close()
            applicant.close()
            bbs.close()


def check_invalid_records(binary, data, users, catalog):
    # A rights record with an invalid checksum must never grant access.
    original = users.read_bytes()
    users.write_bytes(original[:-1] + bytes([original[-1] ^ 1]))
    result = subprocess.run(
        [binary, '0', str(data), str(users), str(catalog)], capture_output=True, timeout=10
    )
    assert result.returncode != 0 and users.read_bytes() != original
    users.write_bytes(original)
    bad = bytearray(original)
    offset = next(i for i in range(8, len(bad), 128) if bad[i] == ord('L'))
    bad[offset + 8] = 6
    checksum = 2166136261
    for byte in bad[offset : offset + 124]:
        checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
    struct.pack_into('<I', bad, offset + 124, checksum)
    users.write_bytes(bad)
    result = subprocess.run(
        [binary, '0', str(data), str(users), str(catalog)], capture_output=True, timeout=10
    )
    assert result.returncode != 0 and users.read_bytes() == bad
    users.write_bytes(original)
    return original


def check_short_write(binary, data, users, admins, catalog, original):
    import fault_io as resource

    limit = len(original) + 64

    def size_limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

    bbs = Server(
        binary,
        data,
        members=users,
        admins=admins,
        catalog=catalog,
        preexec_fn=size_limit,
        options=["--user-log", "-"],
    )
    alice = Client(bbs.port)
    try:
        auth(alice, 'alice')
        cmd(alice, 'LEVEL 2 1', b'ERR member storage unavailable')
    finally:
        alice.close()
        bbs.close()
    assert users.stat().st_size == limit
    result = subprocess.run(
        [binary, '0', str(data), str(users), str(catalog)], capture_output=True, timeout=10
    )
    assert result.returncode != 0
    users.write_bytes(original)


def check_invalid_catalog(binary, data, users, catalog):
    for invalid in ['l6', 'g0', 'g101', 'l2+', 'l2+l3', 'g1+g1', 'l2,g1']:
        catalog.write_text('1|0|' + invalid + '|member|General\n')
        result = subprocess.run(
            [binary, '0', str(data), str(users), str(catalog)], capture_output=True, timeout=10
        )
        assert result.returncode != 0, invalid


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='applicants-') as d:
        application_pages(binary, pathlib.Path(d))
    with tempfile.TemporaryDirectory(prefix='rights-') as d:
        root = pathlib.Path(d)
        data = root / 'notes'
        users = root / 'members'
        admins = root / 'admins'
        catalog = root / 'boards'
        admins.write_text('1\n')
        check_initial_rights(binary, data, users)
        catalog.write_text(
            '1|0|all|member|General\n2|1|l3+g1|l4+g1|Private\n3|2|all|member|Inherited\n4|1|g32|g32|Last group\n5|1|l0|l0|Level zero\n'
        )

        def server(options=None):
            return Server(
                binary, data, members=users, admins=admins, catalog=catalog, options=options
            )

        check_live_rights(server, users)
        check_approval(server, users)
        check_disabled_services(server)
        check_approved_login_after_restart(server)
        check_rights_menus(binary, data, users, admins, catalog)
        original = check_invalid_records(binary, data, users, catalog)
        if os.name == 'posix':
            check_short_write(binary, data, users, admins, catalog, original)
        check_invalid_catalog(binary, data, users, catalog)
        print(
            'PASS: levels 0..5, groups 1/32/33/100, rights readback and no-op, combined and ancestor ACLs, read/write distinction, revocation, persistence, approval and closed registration, disabled features and malformed storage/config rejection'
        )


if __name__ == '__main__':
    run(sys.argv[1])
