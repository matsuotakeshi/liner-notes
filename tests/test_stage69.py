"""RTBBS follow-ups: scopes, privacy opt-in, copy, DOS matching, protocol replay."""

from pathlib import Path
import sys
import tempfile
import subprocess
import hashlib
import time
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd, rows

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from transfer_connectors import LineConnector


def register_members(binary, board, users, admins):
    server = Server(binary, board, members=users)
    for name in ('admin', 'sigop', 'alice', 'bob'):
        client = Client(server.port)
        auth(client, name, True)
        client.close()
    server.close()
    admins.write_text('1\n')


def configure_forums(admin):
    for spec in (
        '2|1|member|member|Forum|info',
        '3|2|l2+g10|l2+g10|Child|info',
        '4|1|member|member|Outside|info',
    ):
        assert cmd(admin, 'BOARDSET ' + spec).startswith(b'BOARD UPDATED')
    assert cmd(admin, 'SIGOP 2 2').startswith(b'SIGOP SET')


def check_delegated_roles(sigop):
    assert cmd(sigop, 'BOARDSET 5|2|member|member|New|info').startswith(b'BOARD UPDATED')
    assert cmd(sigop, 'BOARDSET 3|2|l2+g10|l2+g10|Renamed|info').startswith(b'BOARD UPDATED')
    assert cmd(sigop, 'BOARDSET 4|2|member|member|Stolen|info').startswith(b'ERR')
    assert cmd(sigop, 'BOARDSET 3|4|member|member|Escape|info').startswith(b'ERR')
    assert cmd(sigop, 'SIGOP 5 4').startswith(b'SIGOP SET')
    assert cmd(sigop, 'SIGOP 2 2').startswith(b'ERR')
    assert cmd(sigop, 'SIGOP 4 2').startswith(b'ERR')
    assert cmd(sigop, 'BOARD 3').startswith(b'BOARD 3')
    assert cmd(sigop, 'GROUP 3 10').startswith(b'RIGHTS 3')
    assert cmd(sigop, 'GROUP 3 11').startswith(b'ERR')
    assert cmd(sigop, 'GROUP 1 10').startswith(b'ERR')


def check_vault_delegation(admin, sigop):
    for path in ('-', 'files', 'files/child', 'target', 'other'):
        assert cmd(admin, 'FILEBOARDSET ' + path + '|member|member') == b'FILEBOARD UPDATED'
    for path in ('files', 'target'):
        assert cmd(admin, 'FILEBOARDSIGOP ' + path + '|2') == b'FILEBOARD UPDATED'
    assert cmd(sigop, 'FILEBOARDSET files/new|member|member') == b'FILEBOARD UPDATED'
    assert cmd(sigop, 'FILEBOARDSIGOP files/child|4') == b'FILEBOARD UPDATED'
    assert cmd(sigop, 'FILEBOARDSIGOP files|4') == b'ERR vault denied'
    assert cmd(sigop, 'FILEBOARDSET other|none|none') == b'ERR vault denied'


def upload_category_files(server):
    api = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    ids = []
    try:
        for path, name in [
            ('files', 'README'),
            ('files', 'FOO.TXT'),
            ('files/child', 'CHILD.TXT'),
            ('other', 'OUT.TXT'),
        ]:
            # The upload category API and protocol metadata must coexist.
            api.upload_category = path
            data = ('payload ' + name).encode()
            ident = api.begin(
                len(data), hashlib.sha256(data).hexdigest(), name, 'description ' + name
            )
            api.write(ident, 0, data)
            api.finish(ident)
            ids.append(ident)
    finally:
        api.close()
    assert ids == [1, 2, 3, 4], ids


def check_copy_metadata_and_scope(sigop, alice):
    assert cmd(sigop, 'FILEASCII 1 ON') == b'FILE ATTRIBUTE CHANGED 1'
    assert cmd(sigop, 'FILECOPY 1 other') == b'ERR vault denied'
    assert cmd(sigop, 'FILECOPY 1 target') == b'FILE COPIED 1 5'
    details = rows(alice, 'FILE 5', b'END FILE')
    assert b'ASCII ON' in details and b'PROTOCOL COPY' in details, details
    assert cmd(alice, 'FILECOPY 1 target') == b'ERR vault denied'


def check_dos_patterns(alice):
    assert rows(alice, 'FILEBOARD files', b'END FILEBOARD')[0].startswith(b'FILEBOARDSETTING')
    assert cmd(alice, 'BATCH MATCH *.*') == b'BATCH 2 1,2'
    assert cmd(alice, 'BATCH MATCH F??.TXT') == b'BATCH 1 2'
    assert cmd(alice, 'BATCH MATCH F*.T??') == b'BATCH 1 2'
    assert cmd(alice, 'BATCH MATCH README.???') == b'BATCH 1 1'


def check_default_profile_access(alice, sigop):
    assert cmd(alice, 'PROFILESET ADDRESS private-address') == b'PROFILE SAVED'
    assert cmd(alice, 'PROFILESET BIRTHDAY 2000-01-02') == b'PROFILE SAVED'
    assert b'ADDRESS private-address' not in rows(sigop, 'PROFILEID 3', b'END PROFILE')
    assert cmd(alice, 'USERLOG 2').startswith(b'ERR')
    result = rows(alice, 'PROFILEFIND GROUP 10')
    assert any(b'alice' in item for item in result), result


def check_default_policy(start):
    server = start()
    clients = [Client(server.port) for _ in range(4)]
    admin, sigop, alice, bob = clients
    try:
        for client, name in zip(clients, ('admin', 'sigop', 'alice', 'bob')):
            auth(client, name)
        configure_forums(admin)
        sigop.close()
        sigop = Client(server.port)
        clients[1] = sigop
        auth(sigop, 'sigop')
        check_delegated_roles(sigop)
        alice.close()
        alice = Client(server.port)
        clients[2] = alice
        auth(alice, 'alice')
        check_vault_delegation(admin, sigop)
        upload_category_files(server)
        check_copy_metadata_and_scope(sigop, alice)
        check_dos_patterns(alice)
        check_default_profile_access(alice, sigop)
    finally:
        for client in clients:
            client.close()
        server.close()


def check_private_fields(users, alice, sigop):
    journal = Path(str(users) + '.profile')
    unchanged = journal.stat().st_size
    assert cmd(alice, 'PROFILESET ADDRESS changed').startswith(b'ERR profile administrator')
    assert cmd(alice, 'PROFILESET BIRTHDAY 2001-01-02').startswith(b'ERR profile administrator')
    assert journal.stat().st_size == unchanged
    assert cmd(alice, 'PROFILEVIS BIRTHDAY MONTHDAY') == b'PROFILE SAVED'
    data = rows(sigop, 'PROFILEID 3', b'END PROFILE')
    assert b'BIRTHDAY 01-02' in data and not any(b'2000-01-02' in row for row in data)
    assert cmd(alice, 'PROFILEVIS BIRTHDAY PRIVATE') == b'PROFILE SAVED'
    assert not any(
        row.startswith(b'BIRTHDAY ') for row in rows(sigop, 'PROFILEID 3', b'END PROFILE')
    )


def check_profile_search(admin, sigop, alice):
    assert cmd(alice, 'PROFILEFIND GROUP 10') == b'ERR profile search permission'
    assert cmd(sigop, 'PROFILEFIND ADDRESS private') == b'ERR profile search permission'
    assert any(b'alice' in item for item in rows(sigop, 'PROFILEFIND GROUP 10'))
    assert b'ADDRESS private-address' in rows(alice, 'PROFILE', b'END PROFILE')
    assert b'ADDRESS private-address' not in rows(sigop, 'PROFILEID 3', b'END PROFILE')
    assert cmd(admin, 'MEMBERPROFILE 3 ADDRESS admin-change') == b'PROFILE SAVED'
    assert rows(alice, 'USERLOG 2')[0].startswith(b'USERLOG')


def check_replayed_protocols_and_logout(alice):
    assert b'PROTOCOL LINE' in rows(alice, 'FILE 1', b'END FILE')
    assert b'PROTOCOL COPY' in rows(alice, 'FILE 5', b'END FILE')
    assert cmd(alice, 'BATCH ADD 1') == b'BATCH 1 1'
    alice.expect(b'BATCH FILE 1 PENDING')
    assert cmd(alice, 'LOGOUT') == b'LOGGED OUT'
    time.sleep(1.05)
    auth(alice, 'alice')
    assert cmd(alice, 'BATCH LIST') == b'BATCH 0 -'


def check_member_policy(start, users):
    server = start(True)
    admin, sigop, alice = [Client(server.port) for _ in range(3)]
    try:
        for client, name in zip((admin, sigop, alice), ('admin', 'sigop', 'alice')):
            auth(client, name)
        check_private_fields(users, alice, sigop)
        check_profile_search(admin, sigop, alice)
        check_replayed_protocols_and_logout(alice)
    finally:
        admin.close()
        sigop.close()
        alice.close()
        server.close()


def run(binary, ctl):
    binary, ctl = map(lambda item: str(Path(item).resolve()), (binary, ctl))
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        vault = directory / 'vault'
        users = directory / 'users'
        board = directory / 'notes'
        admins = directory / 'admins'
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        register_members(binary, board, users, admins)

        def start(policy=False):
            return Server(
                binary,
                board,
                members=users,
                admins=admins,
                vault=vault,
                options=['--rtbbs-member-policy'] if policy else [],
            )

        check_default_policy(start)
        check_member_policy(start, users)
        output = directory / 'compacted'
        subprocess.run(
            [ctl, 'compact-index', str(vault), str(output)], check=True, capture_output=True
        )
    print(
        'PASS stage69 role boundaries, implicit groups, privacy opt-in, current-board DOS match, copy and protocol replay/compact'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
