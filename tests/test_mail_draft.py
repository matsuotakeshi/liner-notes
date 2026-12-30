"""Durable private mail drafts, conflict handling and atomic send consumption."""

import pathlib
import sys
import tempfile
import subprocess
import os
import signal
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_talk import command
from test_mail import check_mail_records, read


def info(c):
    c.send(b'MAIL DRAFT\n')
    r = c.line()
    assert r.startswith(b'MAIL DRAFT '), r
    return int(r.split()[2])


def save_private_drafts(binary, data, members):
    server = Server(binary, data, members=members)
    alice, bob, peer = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        auth(peer, 'alice')
        command(alice, 'POST article-draft', b'EDIT ')
        command(alice, '/SAVE', b'DRAFT STORED')
        command(alice, '/CANCEL', b'CANCELLED')
        command(alice, 'MAIL SEND bob subject', b'MAIL EDIT ')
        command(alice, '/SAVE', b'MAIL DRAFT SAVED')  # empty body allowed
        revision = info(alice)
        command(bob, 'MAIL RESUME', b'MAIL ERROR unavailable')
        command(peer, 'MAIL SEND bob overwrite', b'MAIL EDIT ')
        command(peer, '/SAVE', b'MAIL ERROR unavailable')
        command(peer, '/CANCEL', b'CANCELLED')
        command(alice, 'MAIL RESUME', b'MAIL DRAFT ')
        alice.send(b'private body\n')
        command(alice, '/SAVE', b'MAIL DRAFT SAVED')
        assert info(alice) > revision
    finally:
        alice.close()
        bob.close()
        peer.close()
        server.close()


def check_stale_editor(alice, peer):
    command(alice, 'MAIL RESUME', b'MAIL DRAFT ')
    command(peer, 'MAIL RESUME', b'MAIL DRAFT ')
    command(alice, '/TITLE new-subject', b'DRAFT TITLE CHANGED')
    command(alice, '/SAVE', b'MAIL DRAFT SAVED')
    command(peer, '/SAVE', b'MAIL ERROR unavailable')
    command(peer, '.', b'MAIL ERROR unavailable')
    command(peer, '/CANCEL', b'CANCELLED')


def check_send_consumes_mail_only(alice, bob):
    command(alice, 'MAIL RESUME', b'MAIL DRAFT ')
    command(alice, '.', b'MAIL SENT 1')
    assert b'new-subject' in read(bob, 1) and b'private body' in read(bob, 1)
    command(alice, 'MAIL RESUME', b'MAIL ERROR unavailable')
    command(alice, '0', b'MAIL CLOSED')
    command(alice, 'RESUME', b'DRAFT RESUMED')
    command(alice, '/CANCEL', b'CANCELLED')  # article draft untouched


def check_deleted_reply_target(alice, bob):
    command(bob, 'MAIL REPLY 1', b'MAIL EDIT ')
    bob.send(b'reply body\n')
    command(bob, '/SAVE', b'MAIL DRAFT SAVED')
    revision = info(bob)
    command(bob, 'MAIL DRAFT DELETE ' + str(revision + 1), b'MAIL ERROR unavailable')
    command(alice, 'MAIL DELETE 1', b'MAIL DELETE CONFIRM')
    command(alice, 'Y', b'MAIL DELETED 1')
    command(bob, 'MAIL RESUME', b'MAIL ERROR unavailable')
    assert info(bob) == revision
    command(bob, 'MAIL DRAFT DELETE ' + str(revision), b'MAIL DRAFT DELETED')


def check_concurrent_drafts(binary, data, members):
    server = Server(binary, data, members=members)
    alice, bob, peer = Client(server.port), Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        auth(peer, 'alice')
        check_stale_editor(alice, peer)
        check_send_consumes_mail_only(alice, bob)
        check_deleted_reply_target(alice, bob)
    finally:
        alice.close()
        bob.close()
        peer.close()
        server.close()


def check_no_drafts_after_restart(binary, data, members):
    server = Server(binary, data, members=members)
    alice, bob = Client(server.port), Client(server.port)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        command(alice, 'MAIL RESUME', b'MAIL ERROR unavailable')
        command(bob, 'MAIL RESUME', b'MAIL ERROR unavailable')
    finally:
        alice.close()
        bob.close()
        server.close()


def check_telnet_editor(binary, data, members, lang):
    server = Server(binary, data, members=members, menu=True, telnet=True, language=lang)
    alice = Telnet(server.port)
    prompt = b'0 exit)> ' if lang == 'en' else '0終了)> '.encode()
    body_prompt = b'Body > ' if lang == 'en' else '本文 > '.encode()
    try:
        alice.until()
        alice.cmd('LOGIN alice', b'> ')
        alice.cmd(PASSWORD)
        alice.cmd('MAIL SEND bob subject', body_prompt)
        alice.cmd('hello', body_prompt)
        saved = alice.cmd('/SAVE', prompt)
        assert (b'draft saved' if lang == 'en' else '下書きを保存'.encode()) in saved
        alice.cmd('MAIL RESUME', body_prompt)
        helptext = alice.cmd('/HELP', body_prompt)
        assert b'MAIL RESUME' in helptext
        preview = alice.cmd('/PREVIEW', body_prompt)
        assert b'hello' in preview
        alice.cmd('.', prompt)
    finally:
        alice.close()
        server.close()


def restart_incomplete(binary, data, members):
    result = subprocess.run(
        [binary, '0', str(data), str(members)], capture_output=True, timeout=10
    )
    return result


def check_partial_save(binary, data, members, directory, raw):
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
        command(alice, 'MAIL SEND bob failure', b'MAIL EDIT ')
        alice.send(b'kept body\n')
        command(alice, '/SAVE', b'MAIL ERROR storage')
        command(alice, '/TITLE retained', b'DRAFT TITLE CHANGED')
        command(alice, '/CANCEL', b'CANCELLED')
    finally:
        alice.close()
        server.close()
    assert (directory / 'members.mail').stat().st_size == limit
    result = restart_incomplete(binary, data, members)
    assert result.returncode and (directory / 'members.mail').stat().st_size == limit
    (directory / 'members.mail').write_bytes(raw)


def check_truncation(binary, data, members, directory, raw):
    (directory / 'members.mail').write_bytes(raw[:-1])
    result = restart_incomplete(binary, data, members)
    assert result.returncode and (directory / 'members.mail').read_bytes() == raw[:-1]


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='maildraft-') as d:
        directory = pathlib.Path(d)
        data = directory / 'bbs'
        members = directory / 'members'
        save_private_drafts(binary, data, members)
        check_concurrent_drafts(binary, data, members)
        check_no_drafts_after_restart(binary, data, members)
        for lang in ['en', 'ja']:
            check_telnet_editor(binary, data, members, lang)
        raw = (directory / 'members.mail').read_bytes()
        assert set(b'WCRD') <= check_mail_records(raw)
        if os.name == 'posix':
            check_partial_save(binary, data, members, directory, raw)
        check_truncation(binary, data, members, directory, raw)
    print(
        'PASS: mail draft empty/save/restart/resume, article isolation, owner isolation, concurrent stale-save/send rejection, atomic send removal, deleted reply target and revision-checked deletion'
    )


if __name__ == '__main__':
    run(sys.argv[1])
