"""Private attachment transport, durable drafts, access and reference reclamation."""

import hashlib
import pathlib
import sys
import tempfile
import subprocess
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from chat_fixture import command
from test_mail import check_mail_records, read
from test_ui import Menu

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'scripts'))
from transfer_connectors import MailConnector, RemoteError
from notes_compact import compact


def denied(fn):
    try:
        fn()
    except RemoteError as e:
        assert str(e) in (
            'ERR no file',
            'ERR vault denied',
            'ERR vault disabled',
            'ERR feature disabled',
            'ERR session revoked',
        ), str(e)
    else:
        raise AssertionError('private data accessible')


def register_members(binary, data, members):
    server = Server(binary, data, members=members)
    alice, bob, carol = [Client(server.port) for _ in range(3)]
    try:
        for client, name in [(alice, 'alice'), (bob, 'bob'), (carol, 'carol')]:
            auth(client, name, True)
    finally:
        alice.close()
        bob.close()
        carol.close()
        server.close()


def upload_private_file(sender, recipient, sysop, payload, digest):
    ident = sender.begin(len(payload), digest, '秘密.bin', 'private')
    sender.write(ident, 0, payload[:600])
    assert sender.status(ident)[1] == 600
    denied(lambda: recipient.status(ident))
    denied(lambda: sysop.status(ident))
    for offset in range(600, len(payload), 600):
        sender.write(ident, offset, payload[offset : offset + 600])
    assert sender.finish(ident) == (len(payload), digest)
    denied(lambda: recipient.info(ident))
    denied(lambda: sysop.read(ident, 0))
    return ident


def check_draft_and_delivery(alice, bob, recipient, sysop, ident, payload, digest):
    command(alice, 'MAIL SEND bob attached', b'MAIL EDIT ')
    command(alice, f'/ATTACH {ident}', b'MAIL ATTACHMENT ')
    alice.send(b'body\n')
    command(alice, '/SAVE', b'MAIL DRAFT SAVED')
    denied(lambda: recipient.info(ident))  # recipient cannot read the sender draft
    command(alice, f'MAIL DROP {ident} CONFIRM', b'MAIL ERROR unavailable')
    command(alice, 'MAIL RESUME', b'MAIL ATTACHMENT ')
    assert alice.line().startswith(b'MAIL DRAFT ')
    command(alice, '.', b'MAIL SENT 1')
    assert b'MAIL ATTACHMENT' in read(bob, 1)
    assert recipient.info(ident) == (len(payload), digest)
    assert recipient.read(ident, 0) == payload[:768]
    denied(lambda: sysop.info(ident))
    denied(lambda: sysop.read(ident, 0))  # SYSOP cannot read
    command(bob, 'MAIL SEND alice not-owner', b'MAIL EDIT ')
    command(bob, f'/ATTACH {ident}', b'MAIL ERROR unavailable')
    command(bob, '/CANCEL', b'CANCELLED')


def keep_shared_draft(alice, bob, recipient, ident, payload, digest):
    command(alice, 'MAIL SEND bob shared', b'MAIL EDIT ')
    command(alice, f'/ATTACH {ident}', b'MAIL ATTACHMENT ')
    alice.send(((b'x' * 1022 + b'\r\n') * 16).replace(b'\r\n', b'\n') + b'.\n')
    alice.expect(b'MAIL SENT 2')
    command(bob, 'MAIL DELETE 1', b'MAIL DELETE CONFIRM')
    command(bob, 'Y', b'MAIL DELETED 1')
    assert recipient.info(ident) == (len(payload), digest)
    # A saved draft retains the shared attachment across restart/compaction.
    command(alice, 'MAIL SEND bob saved', b'MAIL EDIT ')
    command(alice, f'/ATTACH {ident}', b'MAIL ATTACHMENT ')
    command(alice, '/SAVE', b'MAIL DRAFT SAVED')


def share_attachment(start, payload, digest):
    server = start(options=['--disable', 'vault'])
    alice, bob = [Client(server.port) for _ in range(2)]
    sender, recipient, sysop = [
        MailConnector('127.0.0.1', server.port, login, PASSWORD)
        for login in ('alice', 'bob', 'carol')
    ]
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        ident = upload_private_file(sender, recipient, sysop, payload, digest)
        check_draft_and_delivery(alice, bob, recipient, sysop, ident, payload, digest)
        keep_shared_draft(alice, bob, recipient, ident, payload, digest)
    finally:
        alice.close()
        bob.close()
        sender.close()
        recipient.close()
        sysop.close()
        server.close()
    return ident


def compact_journal(journal, root):
    original = journal.read_bytes()
    assert set(b'vtRD') <= check_mail_records(original)
    output = root / 'mail.compacted'
    compact('mail', journal, output)
    journal.write_bytes(output.read_bytes())


def drop_last_reference(alice, bob, sender, recipient, ident, payload, digest, root):
    assert recipient.info(ident) == (len(payload), digest)
    assert len(read(bob, 2)) > 16000
    command(bob, 'MAIL DELETE 2', b'MAIL DELETE CONFIRM')
    command(bob, 'Y', b'MAIL DELETED 2')
    denied(lambda: recipient.info(ident))
    assert sender.info(ident) == (len(payload), digest)
    command(alice, 'MAIL RESUME', b'MAIL ATTACHMENT ')
    assert alice.line().startswith(b'MAIL DRAFT ')
    command(alice, '/DETACH', b'MAIL ATTACHMENT 0')
    command(alice, '/SAVE', b'MAIL DRAFT SAVED')
    denied(lambda: sender.info(ident))
    assert not (root / 'members.mailfiles' / f'{ident:08}.bin').exists()


def remove_unsent_uploads(alice, sender):
    # Unsent upload can be removed, including an unfinished reservation.
    staged = sender.begin(0, hashlib.sha256(b'').hexdigest(), 'empty', '')
    sender.finish(staged)
    command(alice, f'MAIL DROP {staged} CONFIRM', b'MAIL ATTACHMENT REMOVED')
    active = sender.begin(0, hashlib.sha256(b'').hexdigest(), 'cancel', '')
    command(alice, f'MAIL DROP {active} CONFIRM', b'MAIL ATTACHMENT REMOVED')
    assert sender.status(active)[0] == 'CANCELLED'


def check_reclamation(start, root, ident, payload, digest):
    server = start()
    alice, bob = [Client(server.port) for _ in range(2)]
    sender, recipient = [
        MailConnector('127.0.0.1', server.port, login, PASSWORD) for login in ('alice', 'bob')
    ]
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        drop_last_reference(alice, bob, sender, recipient, ident, payload, digest, root)
        remove_unsent_uploads(alice, sender)
        # Unknown source ID and malformed journal never gain access.
        denied(lambda: sender.info(1000))
    finally:
        alice.close()
        bob.close()
        sender.close()
        recipient.close()
        server.close()


def check_interrupted_unlink(start, root, ident, payload):
    # Simulate a crash after the durable hide but before unlink completion.
    blob = root / 'members.mailfiles' / f'{ident:08}.bin'
    blob.write_bytes(payload)
    server = start()
    sender = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        denied(lambda: sender.info(ident))
        assert not blob.exists()
    finally:
        sender.close()
        server.close()


def check_missing_store(start, root):
    # Missing attachment storage must not reset IDs and expose a new file through old mail references.
    store = root / 'members.mailfiles'
    backup = root / 'saved-mailfiles'
    store.rename(backup)
    server = start()
    sender = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        try:
            sender.begin(0, hashlib.sha256(b'').hexdigest(), 'must-not-reuse-id', '')
        except RemoteError as e:
            assert str(e) == 'ERR vault storage'
        else:
            raise AssertionError('missing referenced store was recreated')
        assert not store.exists()
    finally:
        sender.close()
        server.close()
        backup.rename(store)


def check_mail_menus(start):
    for lang in ('ja', 'en'):
        server = start(menu=True, language=lang)
        terminal = Menu(server.port)
        try:
            terminal.until()
            terminal.cmd('LOGIN alice', '> ')
            terminal.cmd(PASSWORD)
            terminal.cmd('PAGER OFF')
            assert 'MAIL' in terminal.cmd('HELP MAIL')
            assert ('メール専用' if lang == 'ja' else 'Private mail') in terminal.cmd(
                'MAIL FILES', '0終了)> ' if lang == 'ja' else '0 exit)> '
            )
        finally:
            terminal.close()
            server.close()


def check_disabled_mail(start):
    # Both storage and transfer paths obey mail feature switch.
    server = start(options=['--disable', 'mail'])
    sender = MailConnector('127.0.0.1', server.port, 'alice', PASSWORD)
    try:
        denied(lambda: sender.begin(0, hashlib.sha256(b'').hexdigest(), 'disabled', ''))
    finally:
        sender.close()
        server.close()


def check_truncated_journal(binary, data, members, journal):
    saved = journal.read_bytes()
    journal.write_bytes(saved[:-1])
    result = subprocess.run([binary, '0', str(data), str(members)], capture_output=True, timeout=10)
    assert result.returncode
    journal.write_bytes(saved)


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='mail-attachments-') as directory:
        root = pathlib.Path(directory)
        data = root / 'notes'
        members = root / 'members'
        admins = root / 'admins'
        admins.write_text('3\n')

        def start(**kw):
            return Server(binary, data, members=members, admins=admins, **kw)

        register_members(binary, data, members)
        payload = bytes(range(256)) * 6
        digest = hashlib.sha256(payload).hexdigest()
        ident = share_attachment(start, payload, digest)
        journal = root / 'members.mail'
        compact_journal(journal, root)
        check_reclamation(start, root, ident, payload, digest)
        check_interrupted_unlink(start, root, ident, payload)
        check_missing_store(start, root)
        check_mail_menus(start)
        check_disabled_mail(start)
        check_truncated_journal(binary, data, members, journal)
    print(
        'PASS: private mail uploads, resume, owner/recipient-only reads, SYSOP denial, shared references, drafts, compaction/restart, deletion/reclamation and JP/EN menus'
    )


if __name__ == '__main__':
    run(sys.argv[1])
