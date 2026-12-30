"""Multi-attachment durability/privacy, account lifecycle, connection status and full compaction."""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_stage58 import cmd, rows
from test_ui import Menu
from test_stage60 import password, enter
from test_audit import history

from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from transfer_connectors import MailConnector, RemoteError
import maintenance


def register_accounts(start, root):
    bbs = start(root)
    for name in ('admin', 'alice', 'bob', 'retiring', 'deleted'):
        client = Client(bbs.port)
        auth(client, name, True)
        client.close()
    bbs.close()
    (root / 'admins').write_text('1\n')


def check_connections(alice, admin):
    assert cmd(alice, 'CONNECTIONS') == b'ERR admin required'
    status = rows(admin, 'CONNECTIONS', b'END CONNECTIONS')
    fields = [line.split() for line in status if line.startswith(b'CONNECTION ')]
    assert len(fields) >= 5 and all(len(line) == 13 for line in fields), fields
    assert all(b':' in line[5] and line[4] == b'RAW' for line in fields)
    assert any(int(line[8]) > 0 and int(line[9]) > 0 for line in fields)


def seed_article_history_and_draft(alice, admin):
    assert post(alice, 'kept', 'article body') == 1
    for i in range(4):
        assert cmd(admin, 'HIDE 1') == b'HIDDEN SAVED 1'
        assert cmd(admin, 'RESTORE 1') == b'RESTORED 1'
        assert cmd(alice, f'RETITLE 1 latest-{i}') == b'RETITLED 1'
        assert cmd(admin, 'BOARDOPTIONS 1 BOARD 1 0 0 1000') == b'BOARD OPTIONS SAVED'
        assert cmd(admin, 'INFOEDIT 1') == b'BOARD INFO EDIT'
        admin.send(f'guide-{i}\n'.encode())
        assert cmd(admin, '/SAVE') == b'BOARD INFO SAVED'
        assert cmd(admin, 'SIGOP 1 3') == b'SIGOP SET 1 3'
    password(admin, 1, 'Stage63-board-secret')
    enter(alice, 1, 'Stage63-board-secret')
    assert cmd(alice, 'POST retained-draft').startswith(b'EDIT')
    alice.send(b'retained body\n')
    assert cmd(alice, '/SAVE') == b'DRAFT STORED 1'
    assert cmd(alice, '/CANCEL') == b'CANCELLED'


def check_member_removal(root, alice, admin, retiring, deleted):
    assert cmd(retiring, 'PROFILESET MACHINE retired-private-machine') == b'PROFILE SAVED'
    assert cmd(admin, 'DELETEUSER 1 CONFIRM') == b'ERR protected member'
    assert cmd(alice, 'DELETEUSER 3 CONFIRM') == b'ERR admin required'
    assert cmd(admin, 'DELETEAPPLICATION 3 CONFIRM') == b'ERR member state'
    assert cmd(admin, 'DELETEUSER 5 CONFIRM') == b'MEMBER REMOVED 5 KIND 4'
    removed_size = (root / 'members').stat().st_size
    assert cmd(admin, 'DELETEUSER 5 CONFIRM') == b'ERR no member'
    assert (root / 'members').stat().st_size == removed_size
    # Every subsequent operation from the old session is rejected/disconnected.
    try:
        deleted.send(b'POST forbidden\n')
        reply = deleted.line()
    except (OSError, AssertionError):
        reply = b''
    assert not reply.startswith(b'EDIT')
    assert cmd(retiring, 'RETIRE CONFIRM').startswith(
        (b'MEMBER REMOVED', b'ERR session revoked')
    )


def save_mail_draft(alice, connector):
    attachment_ids = []
    for i in range(17):
        payload = ('attachment-' + str(i)).encode()
        ident = connector.begin(
            len(payload), hashlib.sha256(payload).hexdigest(), f'{i}.bin', 'attachment'
        )
        connector.write(ident, 0, payload)
        connector.finish(ident)
        attachment_ids.append(ident)
    assert cmd(alice, 'MAIL SEND bob multiple').startswith(b'MAIL EDIT')
    for ident in attachment_ids[:16]:
        assert cmd(alice, f'/ATTACH {ident}').startswith(b'MAIL ATTACHMENT')
    assert cmd(alice, f'/ATTACH {attachment_ids[16]}') == b'MAIL ERROR unavailable'
    assert cmd(alice, f'/ATTACH {attachment_ids[0]}').startswith(b'MAIL ATTACHMENT')  # idempotent
    assert cmd(alice, f'/DETACH {attachment_ids[1]}').startswith(b'MAIL ATTACHMENT')
    assert cmd(alice, f'/ATTACH {attachment_ids[16]}').startswith(b'MAIL ATTACHMENT')
    alice.send(b'body with sixteen files\n')
    assert cmd(alice, '/SAVE') == b'MAIL DRAFT SAVED'
    return attachment_ids


def prepare_live_state(start, root):
    bbs = start(root)
    alice = Client(bbs.port)
    bob = Client(bbs.port)
    admin = Client(bbs.port)
    retiring = Client(bbs.port)
    deleted = Client(bbs.port)
    connector = None
    try:
        for client, name in [
            (alice, 'alice'),
            (bob, 'bob'),
            (admin, 'admin'),
            (retiring, 'retiring'),
            (deleted, 'deleted'),
        ]:
            auth(client, name)
        check_connections(alice, admin)
        seed_article_history_and_draft(alice, admin)
        check_member_removal(root, alice, admin, retiring, deleted)
        for i in range(12):
            assert cmd(alice, f'PROFILESET MACHINE machine-{i}') == b'PROFILE SAVED'
            assert cmd(alice, 'PAGER ON' if i % 2 else 'PAGER OFF').startswith(b'PAGER')
            assert cmd(alice, 'PREFS SAVE').startswith(b'PREFS SAVED')
        connector = MailConnector('127.0.0.1', bbs.port, 'alice', PASSWORD)
        attachment_ids = save_mail_draft(alice, connector)
    finally:
        if connector:
            connector.close()
        for client in (alice, bob, admin, retiring, deleted):
            client.close()
        bbs.close()
    return attachment_ids


def check_pending_requests(start, root):
    # Pending requests have a distinct terminal state; IDs/names are reserved.
    bbs = start(root, options=['--registration', 'approval'])
    admin = Client(bbs.port)
    try:
        auth(admin, 'admin')
        for name, action, ident in [
            ('rejectme', 'REJECT', 6),
            ('deleteme', 'DELETEAPPLICATION', 7),
        ]:
            client = Client(bbs.port)
            try:
                client.send(f'REGISTER {name}\n'.encode())
                client.expect(b'PASSWORD')
                client.send((PASSWORD + '\n').encode())
                assert client.line() == b'APPLICATION SAVED'
            finally:
                client.close()
            result = cmd(admin, f'{action} {ident} CONFIRM')
            assert (
                result
                == f'MEMBER REMOVED {ident} KIND {1 if action == "REJECT" else 2}'.encode()
            ), result
            removed_size = (root / 'members').stat().st_size
            assert cmd(admin, f'{action} {ident} CONFIRM') == b'ERR no member'
            assert (root / 'members').stat().st_size == removed_size
        assert not any(line.startswith(b'APPLICATION ') for line in rows(admin, 'APPLICATIONS'))
    finally:
        admin.close()
        bbs.close()


def check_resumed_delivery(alice, bob):
    alice.send(b'MAIL RESUME\n')
    resume = []
    while True:
        line = alice.line()
        resume.append(line)
        if line.startswith(b'MAIL DRAFT '):
            break
    assert sum(line.startswith(b'MAIL ATTACHMENT ') for line in resume) == 16
    assert cmd(alice, '.') == b'MAIL SENT 1'
    bob.send(b'MAIL READ 1\n')
    received = []
    while True:
        line = bob.line()
        received.append(line)
        if line == b'MAIL END':
            break
    assert sum(line.startswith(b'MAIL ATTACHMENT ') for line in received) == 16


def check_attachment_access(bbs, attachment_ids):
    private = MailConnector('127.0.0.1', bbs.port, 'admin', PASSWORD)
    receiver = MailConnector('127.0.0.1', bbs.port, 'bob', PASSWORD)
    try:
        for ident in [attachment_ids[0], attachment_ids[16]]:
            assert receiver.read(ident, 0)
        for ident in attachment_ids:
            try:
                private.info(ident)
            except RemoteError:
                pass
            else:
                raise AssertionError('SYSOP can read another member attachment')
        try:
            receiver.info(attachment_ids[1])
        except RemoteError:
            pass
        else:
            raise AssertionError('detached file visible to recipient')
    finally:
        private.close()
        receiver.close()


def check_mail_after_restart(start, root, attachment_ids):
    bbs = start(root)
    alice = Client(bbs.port)
    bob = Client(bbs.port)
    admin = Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        auth(admin, 'admin')
        check_resumed_delivery(alice, bob)
        check_attachment_access(bbs, attachment_ids)
    finally:
        alice.close()
        bob.close()
        admin.close()
        bbs.close()


def compact_and_check_source(root, workdir, tools):
    before = maintenance.inventory(root)[0]
    archive = workdir / 'backup.tar.gz'
    maintenance.backup(root, 'notes', 'members', archive)
    report = maintenance.restore(
        archive, workdir / 'compact', compact=True, all_stores=True, tools_dir=tools
    )
    assert any(item.get('kind') == 'members-snapshot' for item in report['changes'])
    assert any(
        item.get('kind') == 'profile-snapshot' and item['saved_bytes'] > 0
        for item in report['changes']
    )
    assert any(
        item.get('kind') == 'vault-snapshot' and item['saved_bytes'] > 0
        for item in report['changes']
    )
    assert maintenance.inventory(root)[0] == before
    compacted = workdir / 'compact'
    assert b'retired-private-machine' not in (compacted / 'members.profile').read_bytes()
    return compacted


def check_restored_article_and_draft(alice):
    assert cmd(alice, 'READ 1') == b'ERR board unavailable'
    enter(alice, 1, 'Stage63-board-secret')
    assert read(alice, 1)[1:] == ('latest-3', 'article body\r\n')
    assert b'guide-3' in b'\n'.join(rows(alice, 'INFO 1', b'END INFO'))
    alice.send(b'RESUME\n')
    draft = []
    while True:
        line = alice.line()
        draft.append(line)
        if line.startswith(b'DRAFT '):
            break
    assert cmd(alice, '.') == b'SAVED 2'
    assert read(alice, 2)[2] == 'retained body\r\n'


def check_compacted_audit(bbs):
    audit = Client(bbs.port)
    try:
        auth(audit, 'admin')
        events, _ = history(audit)
        assert [e[4] for e in events] == ['RETITLE', 'RESTORE'], events
    finally:
        audit.close()


def check_removed_logins(bbs):
    for name in ('retiring', 'deleted', 'rejectme', 'deleteme'):
        client = Client(bbs.port)
        try:
            client.send(f'LOGIN {name}\n'.encode())
            client.expect(b'PASSWORD')
            client.send((PASSWORD + '\n').encode())
            assert client.line() == b'ERR authentication'
        finally:
            client.close()


def check_attachment_cleanup(bbs, bob, compacted, attachment_ids):
    receiver = MailConnector('127.0.0.1', bbs.port, 'bob', PASSWORD)
    try:
        assert receiver.read(attachment_ids[16], 0) == b'attachment-16'
    finally:
        receiver.close()
    assert cmd(bob, 'MAIL DELETE 1').startswith(b'MAIL DELETE CONFIRM')
    assert cmd(bob, 'Y') == b'MAIL DELETED 1'
    for ident in attachment_ids[:1] + attachment_ids[2:]:
        assert not (compacted / 'members.mailfiles' / f'{ident:08}.bin').exists()
    assert (
        compacted / 'members.mailfiles' / f'{attachment_ids[1]:08}.bin'
    ).exists()  # unused upload remains owner-managed


def check_compacted_state(start, compacted, attachment_ids):
    bbs = start(compacted)
    alice = Client(bbs.port)
    bob = Client(bbs.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        check_restored_article_and_draft(alice)
        check_compacted_audit(bbs)
        assert b'machine-11' in b'\n'.join(rows(alice, 'PROFILEID 2', b'END PROFILE'))
        check_removed_logins(bbs)
        check_attachment_cleanup(bbs, bob, compacted, attachment_ids)
    finally:
        alice.close()
        bob.close()
        bbs.close()


def check_admin_menu(start, compacted):
    # The external administrator menu uses the expanded localized renderer.
    bbs = start(compacted, menu=True)
    terminal = Menu(bbs.port)
    try:
        terminal.until()
        terminal.cmd('LOGIN admin', '> ')
        terminal.cmd(PASSWORD)
        terminal.cmd('PAGER OFF')
        screen = terminal.cmd('CONNECTIONS')
        assert 'Connected ' in screen and 'RX ' in screen, screen
    finally:
        terminal.close()
        bbs.close()


def run(binary, vaultctl, memberctl):
    binary, vaultctl, memberctl = [str(Path(executable).resolve()) for executable in (binary, vaultctl, memberctl)]
    with tempfile.TemporaryDirectory(prefix='stage63-') as tmp:
        workdir = Path(tmp)
        root = workdir / 'live'
        root.mkdir()
        tools = workdir / 'tools'
        tools.mkdir()
        for name, source in [('vaultctl', vaultctl), ('memberctl', memberctl)]:
            shutil.copy2(source, tools / (name + ('.exe' if os.name == 'nt' else '')))

        def cli(*args):
            result = subprocess.run([vaultctl] + list(map(str, args)), capture_output=True)
            assert result.returncode == 0, (args, result.stderr)
            return result.stdout

        cli('init', root / 'vault')
        (root / 'payload').write_bytes(b'public')
        cli('import', root / 'vault', root / 'payload', 'public.bin', 'first')
        for i in range(20):
            cli('describe', root / 'vault', 1, 'description' + str(i))

        def start(where, options=None, menu=False):
            return Server(
                binary,
                where / 'notes',
                members=where / 'members',
                vault=where / 'vault',
                admins=where / 'admins' if (where / 'admins').exists() else None,
                options=options,
                menu=menu,
                language='en',
            )

        register_accounts(start, root)
        attachment_ids = prepare_live_state(start, root)
        check_pending_requests(start, root)
        check_mail_after_restart(start, root, attachment_ids)
        compacted = compact_and_check_source(root, workdir, tools)
        check_compacted_state(start, compacted, attachment_ids)
        check_admin_menu(start, compacted)
    print(
        'PASS stage63: connection status, protected lifecycle, pending rejection/deletion, retire, 16 attachments, restart/draft/privacy/reclamation, full state compaction'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
