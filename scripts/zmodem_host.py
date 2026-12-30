"""Runtime-owned ZMODEM helper: wire on stdio, authenticated vault RPC on FD 3.
No password, journal path, or network listener is provided to this process.
"""

import time
import argparse
import os
import pathlib
import signal
import socket
import tempfile
import stat
import unicodedata
from transfer_connectors import (
    Protocol,
    LineConnector,
    MailConnector,
    MailProtocol,
    download_begin,
    download_done,
)
from zmodem_connector import (
    ZmodemProcess,
    TransferFailure,
    safe_name,
    MAX_BYTES,
    MAX_BATCH_BYTES,
    MAX_BATCH_FILES,
)
from legacy_transfer import LegacyEngine
from vault_zmodem import (
    receive,
    send,
    runtime_receive,
    PublicationFailure,
    check_member,
    stage_download,
)
from transfer_spool import personal_stage

PERSONAL_MAX = 10240
# Both directions on FD 3 use hex blocks. Match CHUNK_BYTES in src/zmodem_host.c.
PERSONAL_BLOCK_BYTES = 500

RECEIVE_ACTIONS = (
    'receive',
    'receive-in',
    'receive-mail',
    'receive-mail-many',
    'receive-mail-many-resume',
    'receive-many',
    'receive-resume',
    'receive-many-resume',
    'receive-mail-resume',
)
BATCH_SEND_ACTIONS = ('batch', 'batch-mail')
PERSONAL_ACTIONS = ('receive-pfile', 'receive-pfile-bin', 'send-pfile-bin')
TRANSFER_ACTIONS = RECEIVE_ACTIONS + ('send-mail', 'send') + BATCH_SEND_ACTIONS + PERSONAL_ACTIONS


class LocalProtocol(Protocol):
    def __init__(self):
        self.sock = socket.socket(fileno=3)
        self.sock.settimeout(10)
        self.buf = bytearray()
        self.telnet = False
        self.binary_stream = False

    def send(self, text):
        if '\n' in text or '\r' in text or len(text.encode()) > 1024:
            raise ValueError('Invalid control request')
        self.sock.sendall(text.encode() + b'\n')

    def receive(self):
        data = self.sock.recv(4096)
        if not data:
            raise ValueError('Runtime disconnected')
        self.buf.extend(data)
        if len(self.buf) > 32768:
            raise ValueError('Oversized reply')


def batch_path(directory, name, ident):
    """Keep duplicate output names unique and within the connector byte limit."""
    name = safe_name(name)
    root = pathlib.Path(directory)
    path = root / name
    attempt = 0
    while path.exists():
        prefix = str(ident) + '-' if not attempt else str(ident) + '-' + str(attempt) + '-'
        tail = name.encode('utf-8')[: 100 - len(prefix)].decode('utf-8', errors='ignore')
        path = root / safe_name(prefix + tail)
        attempt += 1
    return path


def personal_data(path, *, binary):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as source:
        info = os.fstat(source.fileno())
        if (
            not stat.S_ISREG(info.st_mode)
            or info.st_uid != os.geteuid()
            or info.st_nlink != 1
            or info.st_size > PERSONAL_MAX
        ):
            raise TransferFailure('Invalid personal file')
        raw = source.read(PERSONAL_MAX + 1)
        if len(raw) != info.st_size:
            raise TransferFailure('Personal file changed while reading')
    return raw if binary else normalize_personal_text(raw)


def normalize_personal_text(raw):
    if len(raw) > PERSONAL_MAX:
        raise TransferFailure('Personal file exceeds 10240 bytes')
    text = raw.decode('utf-8-sig')
    if any(ch not in '\r\n' and unicodedata.category(ch) == 'Cc' for ch in text):
        raise TransferFailure('Control character in personal file')
    text = text.replace('\r\n', '\n').replace('\r', '\n')
    if text and not text.endswith('\n'):
        text += '\n'
    data = text.replace('\n', '\r\n').encode('utf-8')
    if len(data) > PERSONAL_MAX:
        raise TransferFailure('Normalized personal file exceeds 10240 bytes')
    return data


def _personal_receive_size(protocol, count):
    """XMODEM variants need an exact byte count to strip transport padding."""
    size = None
    if protocol in ('x', 's', 'k'):
        if not count.isascii() or not count.isdecimal() or len(count) > 5:
            raise TransferFailure('XMODEM requires an exact byte count')
        size = int(count)
        if size > PERSONAL_MAX:
            raise TransferFailure('Personal file exceeds 10240 bytes')
    elif count:
        raise TransferFailure('Unexpected personal receive argument')
    return size


def receive_personal(connection, args, protocol):
    identity, separator, count = args.text.partition(':')
    if not separator or not identity.isascii() or not identity.isdecimal() or len(identity) > 20:
        raise TransferFailure('Invalid personal receive session')
    if args.action == 'send-pfile-bin':
        if count or protocol != 'z':
            raise TransferFailure('Invalid personal send request')
        send_personal(connection, args, int(identity))
        return
    size = _personal_receive_size(protocol, count)

    def authorize():
        check_member(connection)

    authorize()
    with personal_stage(args.spool_root, int(identity), args.ident) as (directory, lease_fd):
        engine = ZmodemProcess(
            args.receiver,
            args.sender,
            args.timeout,
            process_group=False,
            protocol='x' if size is not None else protocol,
            filename='personal.txt' if size is not None else None,
            expected_size=size,
            x_variant=protocol,
            file_limit=PERSONAL_MAX if size is None else size + 1023,
            lease_fd=lease_fd,
            scratch_directory=args.spool_root,
        )
        path = engine.receive(directory, 0, 1, authorize)
        data = personal_data(path, binary=args.action == 'receive-pfile-bin')
    authorize()
    for start in range(0, len(data), PERSONAL_BLOCK_BYTES):
        connection.protocol.send('PFILE ' + data[start : start + PERSONAL_BLOCK_BYTES].hex())
    connection.protocol.send(f'DONE OK 0 {len(data)}')


def _copy_personal_blocks(connection, output):
    """Read the bounded FD 3 stream, allowing one extra reply for END."""
    size = 0
    max_blocks = (PERSONAL_MAX + PERSONAL_BLOCK_BYTES - 1) // PERSONAL_BLOCK_BYTES
    for _ in range(max_blocks + 1):
        connection.protocol.send('NEXT')
        line = connection.protocol.line()
        if line == b'END':
            break
        if not line.startswith(b'DATA ') or not 5 < len(line) <= 5 + 2 * PERSONAL_BLOCK_BYTES:
            raise TransferFailure('Invalid personal block')
        chunk = bytes.fromhex(line[5:].decode('ascii'))
        size += len(chunk)
        if chunk.hex().encode() != line[5:] or size > PERSONAL_MAX:
            raise TransferFailure('Invalid personal data')
        output.write(chunk)
    else:
        raise TransferFailure('Missing personal end')
    return size


def send_personal(connection, args, session):
    def authorize():
        check_member(connection)

    authorize()
    with personal_stage(args.spool_root, session, args.ident) as (directory, lease_fd):
        path = directory / 'personal.bin'
        with path.open('xb') as output:
            size = _copy_personal_blocks(connection, output)
        authorize()
        engine = ZmodemProcess(
            args.receiver,
            args.sender,
            args.timeout,
            process_group=False,
            lease_fd=lease_fd,
            scratch_directory=args.spool_root,
        )
        engine.send(path, 0, 1, authorize)
    authorize()
    connection.protocol.send(f'DONE OK 0 {size}')


def parse_arguments():
    p = argparse.ArgumentParser()
    p.add_argument('--receiver', required=True)
    p.add_argument('--sender', required=True)
    p.add_argument('--spool-root', required=True)
    p.add_argument('--timeout', type=int, default=120)
    p.add_argument('action')
    p.add_argument('ident', type=int)
    p.add_argument('user')
    p.add_argument('text')
    p.add_argument('port', type=int)
    args = p.parse_args()
    os.umask(0o077)
    protocol = 'z'
    if len(args.action) > 2 and args.action[0] in 'xygmtsk' and args.action[1] == '-':
        protocol, args.action = args.action[0], args.action[2:]
    if args.action not in TRANSFER_ACTIONS:
        p.error('Invalid action')
    if protocol != 'z' and args.action not in (
        'receive-in',
        'receive-many',
        'send',
        'batch',
        'receive-mail',
        'receive-mail-many',
        'send-mail',
        'batch-mail',
        'receive-pfile',
    ):
        p.error('Unsupported protocol action')
    return args, protocol


def local_connector(action):
    """Use the runtime's authenticated FD instead of connecting and logging in again."""
    mail = action in (
        'receive-mail',
        'receive-mail-many',
        'receive-mail-many-resume',
        'receive-mail-resume',
        'send-mail',
        'batch-mail',
    )
    connector = MailConnector if mail else LineConnector
    connection = connector.__new__(connector)
    connection.protocol = LocalProtocol()
    if mail:
        connection.protocol = MailProtocol(connection.protocol)
    return connection


def transfer_engine(args, protocol):
    """Validate legacy size hints before passing the remaining text to the receiver."""
    filename = None
    expected_size = None
    if protocol in ('x', 't', 's', 'k') and args.action in ('receive-in', 'receive-mail'):
        parts = (args.text if args.action == 'receive-in' else '-|' + args.text).split('|', 3)
        if len(parts) != 4 or not parts[2].isdigit():
            raise TransferFailure('Use board|filename|bytes|description')
        category, filename, expected_size, description = parts
        safe_name(filename)
        expected_size = int(expected_size)
        if expected_size > MAX_BYTES:
            raise TransferFailure('File too large')
        args.text = category + '|' + description if args.action == 'receive-in' else description
    if protocol in ('z', 'x', 'y', 's', 'k'):
        # The vault and mail ZMODEM upload path owns a private, resumable spool.
        return ZmodemProcess(
            args.receiver,
            args.sender,
            args.timeout,
            process_group=False,
            protocol='x' if protocol in ('s', 'k') else protocol,
            filename=filename,
            expected_size=expected_size,
            x_variant=protocol,
            scratch_directory=args.spool_root,
            keep_incomplete=protocol == 'z',
        )
    return LegacyEngine(protocol, args.timeout, filename, expected_size, args.receiver, args.sender)


def receive_files(connection, engine, args, protocol):
    """Preserve the optional description when resuming a public upload."""
    if args.action in (
        'receive-in',
        'receive-many',
        'receive-resume',
        'receive-many-resume',
    ):
        category, separator, description = args.text.partition('|')
        connection.upload_category = '' if category == '-' else category
        args.text = (
            description
            if separator or args.action not in ('receive-resume', 'receive-many-resume')
            else None
        )
    if protocol != 'z' and args.action == 'receive-in':
        ident, size, _ = receive(
            connection,
            engine,
            '127.0.0.1',
            args.port,
            args.user,
            args.spool_root,
            description=args.text,
        )
    else:
        ident, size, _ = runtime_receive(
            connection,
            engine,
            '127.0.0.1',
            args.port,
            args.user,
            args.spool_root,
            description=args.text,
            batch=args.action
            in (
                'receive-mail-many',
                'receive-mail-many-resume',
                'receive-many',
                'receive-many-resume',
            ),
            resume=args.action
            in (
                'receive-mail-many-resume',
                'receive-resume',
                'receive-many-resume',
                'receive-mail-resume',
            ),
        )
    return ident, size


def download_name(connection, ident):
    """Read up to 16 runtime response lines, stopping at END FILE."""
    connection.protocol.send('FILE ' + str(ident))
    name = None
    for _ in range(16):
        line = connection.protocol.line()
        if line.startswith(b'ERR '):
            raise TransferFailure('File unavailable')
        if line.startswith(b'NAME '):
            name = line[5:].decode('utf-8')
        if line == b'END FILE':
            break
    if not name:
        raise TransferFailure('Missing filename')
    return name


def _stage_batch(connection, directory, ids):
    """Keep request order for receipts and the original size and digest for reauthorization."""
    paths = []
    snapshots = {}
    total = 0
    for ident in ids:
        name = safe_name(download_name(connection, ident))
        length, digest = download_begin(connection, ident)
        total += length
        if not 0 <= length <= MAX_BYTES or total > MAX_BATCH_BYTES:
            raise TransferFailure('Batch exceeds 16 GiB')
        path = batch_path(directory, name, ident)
        stage_download(connection, ident, path, length, digest, batch=True)
        snapshots[ident] = (length, digest)
        paths.append(path)
    return paths, snapshots, total


def send_batch(connection, engine, args):
    ids = [int(x) for x in args.text.split(',')]
    if (
        not 1 <= len(ids) <= MAX_BATCH_FILES
        or len(ids) != len(set(ids))
        or any(not 1 <= i <= 0x7FFFFFFE for i in ids)
    ):
        raise TransferFailure('Invalid batch')
    with tempfile.TemporaryDirectory(prefix='liner-zbatch-', dir=args.spool_root) as directory:
        paths, snapshots, total = _stage_batch(connection, directory, ids)

        def authorize():
            for ident, metadata in snapshots.items():
                if connection.info(ident) != metadata:
                    raise TransferFailure('Batch file unavailable')

        completed_ids = set()

        def completed(path):
            done_id = ids[paths.index(path)]
            if done_id not in completed_ids:
                download_done(connection, done_id)
                completed_ids.add(done_id)

        engine.send_many(paths, 0, 1, authorize, completed=completed)
        if len(completed_ids) != len(ids):
            raise TransferFailure('Incomplete batch receipts')
        return len(ids), total


def _registration_progress(wire):
    """Report both endpoints, throttling intermediate updates on the runtime wire."""
    last_progress = -1.0

    def report(done, total):
        nonlocal last_progress
        now = time.monotonic()
        if done not in (0, total) and now - last_progress < 1:
            return
        last_progress = now
        wire.send(f'PROGRESS {done} {total}')

    return report


def _transfer_files(connection, args, protocol):
    """Return the ID or batch count and byte size for the runtime's DONE response."""
    engine = transfer_engine(args, protocol)
    if protocol != 'z':
        connection.transfer_protocol = protocol
    if args.action in RECEIVE_ACTIONS:
        return receive_files(connection, engine, args, protocol)
    if args.action in BATCH_SEND_ACTIONS:
        return send_batch(connection, engine, args)
    name = args.text or download_name(connection, args.ident)
    size, _ = send(connection, engine, args.ident, args.spool_root, name=name)
    return args.ident, size


def main():
    args, protocol = parse_arguments()
    c = local_connector(args.action)

    def interrupted(*_):
        raise TransferFailure('Runtime stopped transfer')

    for sig in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT):
        signal.signal(sig, interrupted)
    c.registration_progress = _registration_progress(c.protocol)
    try:
        if not 1 <= args.timeout <= 3600:
            raise TransferFailure('Invalid timeout')
        c.protocol.send(f'IDLE {args.timeout}')
        if args.action in PERSONAL_ACTIONS:
            if protocol not in ('z', 'x', 'y', 's', 'k'):
                raise TransferFailure('Unsupported personal receive protocol')
            receive_personal(c, args, protocol)
            return 0
        ident, size = _transfer_files(c, args, protocol)
        c.release_downloads()
        c.protocol.send(f'DONE OK {ident} {size}')
        return 0
    except PublicationFailure as error:
        c.release_downloads()
        c.protocol.send('DONE RECOVER ' + ascii(str(error.directory)))
        return 2
    except (OSError, ValueError) as error:
        c.release_downloads()
        code = getattr(error, "code", "TRANSFER")
        if code not in ("NO_PENDING", "MISMATCH", "RECEIVER", "TIMEOUT"):
            code = "TRANSFER"
        try:
            c.protocol.send("DONE FAIL " + code)
        except (OSError, ValueError):
            pass
        return 1
    finally:
        c.close()


if __name__ == '__main__':
    raise SystemExit(main())
