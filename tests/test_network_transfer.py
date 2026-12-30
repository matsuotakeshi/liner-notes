"""Real Telnet upload/resume/cancel, connector replacement and auth isolation."""

import hashlib
import importlib.util
import json
import pathlib
import subprocess
import sys
import tempfile
from test_board import Server
from test_runtime import Client
from test_members import auth, PASSWORD
from test_vault import downloader
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'scripts'))
from transfer_connectors import LineConnector, Protocol

spec = importlib.util.spec_from_file_location('uploader', ROOT / 'scripts/vault-upload.py')
uploader = importlib.util.module_from_spec(spec)
spec.loader.exec_module(uploader)


def fails(call, text=None):
    try:
        call()
    except (ValueError, OSError) as error:
        if text:
            assert text.casefold() in str(error).casefold(), (text, str(error))
    else:
        raise AssertionError('operation unexpectedly succeeded')


def register_members(binary, data, users):
    server = Server(binary, data, members=users)
    try:
        for name in ['alice', 'bob', 'carol']:
            client = Client(server.port)
            try:
                auth(client, name, True)
            finally:
                client.close()
    finally:
        server.close()


def check_anonymous_upload(server, empty_hash):
    guest = Protocol('127.0.0.1', server.port)
    try:
        guest.request('RAW', lambda x: x == b'RAW')
        fails(
            lambda: guest.request(f'FILESTART 0 {empty_hash} eA== -', lambda x: False),
            'login required',
        )
    finally:
        guest.close()


def interrupt_first_upload(send, interrupt, state):
    fails(
        lambda: send(progress=interrupt, name='日本語.bin', description='binary'),
        'test interruption',
    )
    saved = json.loads(state.read_text(encoding='utf-8'))
    ident = saved['id']
    assert saved['phase'] == 'active' and PASSWORD not in state.read_text(encoding='utf-8')
    return ident


def check_reservation_access(connect, ident, admin):
    carol = connect('carol')
    try:
        fails(lambda: carol.status(ident), 'denied')
        fails(lambda: carol.write(ident, 672, b'x'), 'denied')
        fails(lambda: carol.finish(ident), 'denied')
        fails(lambda: carol.cancel(ident), 'denied')
    finally:
        carol.close()
    fails(lambda: admin.write(ident, 672, b'x'), 'denied')
    assert admin.status(ident)[1] == 672
    fails(lambda: admin.info(ident), 'no file')


def check_rejected_retries(journal, send, source, payload, server, state):
    original = journal.read_bytes()
    fails(lambda: send(), 'exists')
    assert journal.read_bytes() == original
    source.write_bytes(payload + b'x')
    fails(lambda: send(resume=True), 'Source does not match')
    source.write_bytes(payload)
    fails(
        lambda: uploader.upload(
            'wrong-host', server.port, 'bob', PASSWORD, source, state, resume=True
        ),
        'different endpoint',
    )


def check_resume_and_readback(send, ident, payload, journal, server, work_dir):
    progress = []
    result = send(resume=True, progress=lambda a, b: progress.append((a, b)))
    assert (
        result == (ident, len(payload), hashlib.sha256(payload).hexdigest())
        and progress[0][0] == 672
        and progress[-1][0] == len(payload)
    )
    committed = journal.read_bytes()
    assert send(resume=True) == result and journal.read_bytes() == committed
    downloader.download('127.0.0.1', server.port, 'carol', PASSWORD, ident, work_dir / 'received')
    assert (work_dir / 'received').read_bytes() == payload


def check_cancellation(cancel, state, work_dir, send, interrupt, vault):
    fails(lambda: cancel(state), 'syntax')  # published file cannot be deleted by cancellation
    cancel_state = work_dir / 'cancel.json'
    fails(lambda: send(cancel_state, progress=interrupt), 'test interruption')
    second = json.loads(cancel_state.read_text(encoding='utf-8'))['id']
    cancel(cancel_state)
    cancel(cancel_state)
    assert not (vault / f'{second:08d}.part').exists()
    fails(lambda: send(cancel_state, resume=True), 'cannot be resumed')


def check_lost_commit(work_dir, send, journal):
    # Lost commit acknowledgement is recovered from the durable reservation.
    class LostCommit(LineConnector):
        def finish(self, ident):
            super().finish(ident)
            raise OSError('lost commit response')

    commit_state = work_dir / 'commit.json'
    fails(lambda: send(commit_state, connector_factory=LostCommit), 'lost commit response')
    committed = journal.read_bytes()
    send(commit_state, resume=True)
    assert journal.read_bytes() == committed


def check_lost_start(work_dir, send, journal, admin):
    # An uncertain START is never automatically retried, avoiding duplicates.
    class LostStart(LineConnector):
        last = None

        def begin(self, *args):
            LostStart.last = super().begin(*args)
            raise OSError('lost start response')

    uncertain = work_dir / 'uncertain.json'
    fails(lambda: send(uncertain, connector_factory=LostStart), 'lost start response')
    unknown = journal.read_bytes()
    fails(lambda: send(uncertain, resume=True), 'outcome is unknown')
    assert journal.read_bytes() == unknown
    admin.cancel(LostStart.last)


def check_suspended_upload(work_dir, admin, send):
    # Suspension is rechecked on each block and on reauthentication.
    suspended = work_dir / 'suspended.json'

    def suspend(done, total):
        if done == 672:
            admin.protocol.request('SUSPEND 2', lambda x: x == b'SUSPENDED 2')

    fails(lambda: send(suspended, progress=suspend))
    assert admin.status(json.loads(suspended.read_text(encoding='utf-8'))['id'])[1] == 672
    fails(lambda: send(suspended, resume=True))
    admin.protocol.request('RESUME 2', lambda x: x == b'RESUMED 2')
    send(suspended, resume=True)


def check_malformed_frames(connect, journal, empty_hash):
    # Malformed binary/metadata frames cannot mutate the journal.
    line = connect('bob')
    prior = journal.read_bytes()
    try:
        for command in [
            'FILEPUT 1 0 /x==',
            'FILEPUT 1 0 -',
            f'FILESTART 0 {empty_hash} AA== -',
            f'FILESTART 0 {empty_hash} Li4vZXNjYXBl -',
            f'FILESTART 0 {empty_hash} eA== Cg==',
        ]:
            fails(lambda: line.protocol.request(command, lambda x: False), 'syntax')
        assert journal.read_bytes() == prior
    finally:
        line.close()


def check_cli_progress(work_dir, server):
    # Exercise the actual CLI and progress output without exposing password.
    empty = work_dir / 'empty'
    empty.write_bytes(b'')
    cli = subprocess.run(
        [
            sys.executable,
            str(ROOT / 'scripts/vault-upload.py'),
            '--host',
            '127.0.0.1',
            '--port',
            str(server.port),
            '--user',
            'bob',
            '--state',
            str(work_dir / 'cli.json'),
            '--password-stdin',
            str(empty),
        ],
        input=PASSWORD + '\n',
        capture_output=True,
        text=True,
        timeout=20,
    )
    assert cli.returncode == 0 and '100%' in cli.stderr and 'Published file' in cli.stdout, (
        cli.stdout,
        cli.stderr,
    )
    assert PASSWORD not in cli.stdout + cli.stderr + (work_dir / 'cli.json').read_text(
        encoding='utf-8'
    )


def run(binary, ctl):
    binary = str(pathlib.Path(binary).resolve())
    ctl = str(pathlib.Path(ctl).resolve())
    with tempfile.TemporaryDirectory(prefix='network-transfer-') as directory:
        work_dir = pathlib.Path(directory)
        vault = work_dir / 'vault'
        data = work_dir / 'bbs'
        users = work_dir / 'users'
        admins = work_dir / 'admins'
        subprocess.run([ctl, 'init', str(vault)], check=True, capture_output=True)
        register_members(binary, data, users)
        admins.write_text('1\n')
        args = dict(members=users, admins=admins, vault=vault)
        before = {f: f.read_bytes() for f in work_dir.iterdir() if f in (data, users)}
        source = work_dir / 'source.bin'
        payload = bytes(range(256)) * 20 + b'\xff\x00END'
        source.write_bytes(payload)
        state = work_dir / 'upload.json'
        journal = vault / 'index.dat'
        empty_hash = hashlib.sha256(b'').hexdigest()
        server = Server(binary, data, **args, menu=True, telnet=True)
        admin = LineConnector('127.0.0.1', server.port, 'alice', PASSWORD)

        def connect(user):
            return LineConnector('127.0.0.1', server.port, user, PASSWORD)

        def send(path=state, **kwargs):
            return uploader.upload(
                '127.0.0.1', server.port, 'bob', PASSWORD, source, path, **kwargs
            )

        def cancel(path):
            return uploader.cancel('127.0.0.1', server.port, 'bob', PASSWORD, path)

        try:
            check_anonymous_upload(server, empty_hash)

            def interrupt(done, total):
                if done >= 672:
                    raise OSError('test interruption')

            ident = interrupt_first_upload(send, interrupt, state)
            check_reservation_access(connect, ident, admin)
            check_rejected_retries(journal, send, source, payload, server, state)
            check_resume_and_readback(send, ident, payload, journal, server, work_dir)
            check_cancellation(cancel, state, work_dir, send, interrupt, vault)

            check_lost_commit(work_dir, send, journal)

            check_lost_start(work_dir, send, journal, admin)
            check_suspended_upload(work_dir, admin, send)
            check_malformed_frames(connect, journal, empty_hash)
            check_cli_progress(work_dir, server)
        finally:
            admin.close()
            server.close()
        assert all(f.read_bytes() == content for f, content in before.items())
        # A plain socket uses the same connector, independent of Telnet framing.
        server = Server(binary, data, **args)
        try:
            send(work_dir / 'plain.json')
            downloader.download(
                '127.0.0.1', server.port, 'bob', PASSWORD, ident, work_dir / 'plain-download'
            )
        finally:
            server.close()
        print(
            'PASS: real raw/Telnet transfer, resume/progress/cancel, metadata/hash validation, ambiguous START and lost commit handling, ownership/admin isolation, suspension and secret-free state'
        )


if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2])
