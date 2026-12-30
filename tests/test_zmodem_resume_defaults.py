"""Real Telnet: saved description, receiver checks, progress timeout, exact payload."""

from pathlib import Path
from test_zmodem_workflows import spool_contents
import sys
import tempfile
import subprocess
import shlex
import hashlib
import time
import os
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_telnet import Client as Telnet
from test_zmodem_menu import transfer
from test_zupload_retry import cut_sender
from transfer_connectors import LineConnector


def prepare_vault(ctl, vault):
    subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
    subprocess.run(
        [ctl, 'board-set', str(vault), '-', 'all', 'member'], check=True, capture_output=True
    )
    subprocess.run(
        [ctl, 'board-set', str(vault), 'apps', 'member', 'member'],
        check=True,
        capture_output=True,
    )


def prepare_receiver(station, root, receiver, sender, spool):
    # Copy the valid engine receipt so we can test missing receipt without touching the installed one.
    receipt = station / 'receipt.json'
    receipt.write_bytes(Path(receiver + '.liner-notes-resume.json').read_bytes())
    helper = station / 'helper'
    helper.write_text(
        '#!/bin/sh\nexport LINER_NOTES_RESUME_RECEIPT='
        + shlex.quote(str(receipt))
        + '\nexec '
        + shlex.join(
            [
                sys.executable,
                str(root / 'scripts/zmodem_host.py'),
                '--receiver',
                receiver,
                '--sender',
                sender,
                '--spool-root',
                str(spool),
                '--timeout',
                '3',
            ]
        )
        + ' -- "$@"\n'
    )
    helper.chmod(0o700)
    return receipt, helper


def register_sender(binary, notes, users):
    server = Server(binary, notes, members=users)
    member = Client(server.port)
    auth(member, 'alice', True)
    member.close()
    server.close()


def enter_file_board(terminal, payload_file):
    if payload_file:
        terminal.sock.settimeout(1800)
    terminal.until()
    terminal.cmd('LOGIN alice', b'> ')
    terminal.cmd(PASSWORD)
    terminal.cmd('PAGER OFF')
    terminal.cmd('FILEBOARD apps')


def check_resume_guards(terminal, partial, prefix, receipt):
    terminal.cmd('ZRESUME apps|wrong description', b'1 GiB.\r\n')
    assert b'description or single/batch mode differs' in terminal.until()
    assert partial.read_bytes() == prefix
    saved_receipt = receipt.read_bytes()
    receipt.unlink()
    terminal.cmd('ZRESUME', b'1 GiB.\r\n')
    assert b'verification is missing or stale' in terminal.until()
    assert partial.read_bytes() == prefix
    receipt.write_bytes(saved_receipt)


def interrupt_upload(terminal, payload_file, source, sender, spool, receipt):
    name = Path(payload_file).name if payload_file else 'payload with spaces.bin'
    original = Path(payload_file).read_bytes() if payload_file else bytes(range(256)) * 8192
    (source / name).write_bytes(original)
    terminal.cmd('ZUPLOADIN apps|saved description', b'1 GiB.\r\n')
    cut_sender(terminal, sender, source, name)
    assert b'Transfer timed out' in terminal.until()
    partial = next(spool.glob('pending-*/data/*'))
    prefix = partial.read_bytes()
    assert 0 < len(prefix) < len(original)
    check_resume_guards(terminal, partial, prefix, receipt)
    return name, original


def check_resume(terminal, api, sender, name, source, payload_file, original):
    terminal.cmd('ZRESUME', b'1 GiB.\r\n')
    started = time.monotonic()
    code, out, err = transfer(
        terminal,
        sender,
        ['--', name],
        source,
        deadline_seconds=900,
        send_rate=(int(os.environ.get("LINER_TEST_SEND_RATE", "524288")) or None)
        if payload_file
        else 128 * 1024,
    )
    elapsed = time.monotonic() - started
    assert code == 0 and b'published' in out, (code, out, err)
    assert b'Registering received data:' in out, out
    assert api.info(1) == (len(original), hashlib.sha256(original).hexdigest())
    assert elapsed > 3
    if payload_file:
        assert elapsed > 120, elapsed
    return elapsed


def run(binary, ctl, receiver, sender, payload_file=None):
    binary, ctl, receiver, sender = map(
        lambda x: str(Path(x).resolve()), (binary, ctl, receiver, sender)
    )
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='zresume-default-') as tmp:
        station = Path(tmp)
        spool = station / 'spool'
        source = station / 'source'
        spool.mkdir()
        source.mkdir()
        vault = station / 'vault'
        notes = station / 'notes'
        users = station / 'users'
        prepare_vault(ctl, vault)
        receipt, helper = prepare_receiver(station, root, receiver, sender, spool)
        register_sender(binary, notes, users)
        server = Server(
            binary,
            notes,
            members=users,
            vault=vault,
            zhelper=helper,
            menu=True,
            telnet=True,
            language='en',
            options=['--display-dir', str(root / 'resources/default')],
        )
        terminal = Telnet(server.port)
        api = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)
        try:
            server.expected_errors = [
                'ZMODEM failure: TIMEOUT',
                'ZMODEM failure: MISMATCH',
                'ZMODEM failure: RECEIVER',
                'ZMODEM failure: NO_PENDING',
            ]
            enter_file_board(terminal, payload_file)
            name, original = interrupt_upload(
                terminal, payload_file, source, sender, spool, receipt
            )
            elapsed = check_resume(terminal, api, sender, name, source, payload_file, original)
            assert not spool_contents(spool)
            terminal.cmd('ZRESUME', b'1 GiB.\r\n')
            assert b'No interrupted transfer in this board' in terminal.until()
            print(
                f'PASS: bare ZRESUME reuses current board and saved description; missing receipt/mismatch/no partial diagnosed; {len(original)} bytes SHA256 {hashlib.sha256(original).hexdigest()} resumed in {elapsed:.1f}s with 3s idle timeout; original name preserved'
            )
        finally:
            terminal.close()
            api.close()
            server.close()


if __name__ == '__main__':
    run(*sys.argv[1:])
