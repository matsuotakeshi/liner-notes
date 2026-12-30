"""Web transfer commands and private resume metadata. The BBS owns storage and permissions."""

import base64
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile
import time

from .bbs_transport import MAX_RECORD_ID, BridgeError


@dataclass(frozen=True)
class UploadMetadata:
    name: str
    description: str
    category: str
    resume: int

    @classmethod
    def from_headers(cls, headers):
        """Validate browser metadata in wire order before reserving spool space."""
        name = headers.get('X-File-Name', '')
        # Names are UTF-8 base64 so non-ASCII names survive HTTP headers.
        name = base64.b64decode(name, validate=True).decode('utf-8')
        description = headers.get('X-File-Description', '')
        description = (
            base64.b64decode(description, validate=True).decode('utf-8') if description else ''
        )
        category = headers.get('X-File-Board', '')
        if headers.get('X-File-Board-Encoded'):
            category = base64.b64decode(headers['X-File-Board-Encoded'], validate=True).decode(
                'utf-8'
            )
        if category == '-':
            category = ''
        resume = int(headers.get('X-Upload-Resume', '0'))
        if not 0 <= resume <= MAX_RECORD_ID:
            raise ValueError('Invalid resume ID')
        if (
            not name
            or len(name.encode()) > 100
            or any(c in name for c in '/\\\r\n\0')
            or name in ('.', '..')
        ):
            raise ValueError('Invalid filename')
        if (
            len(description.encode()) > 240
            or len(category.encode()) > 48
            or any(ord(c) < 32 for c in description + category)
        ):
            raise ValueError('Invalid description or board')
        return cls(name, description, category, resume)


def _metadata_token(value):
    return base64.b64encode(value.encode('utf-8')).decode('ascii') or '-'


def upload_start(total, digest, name, description, category, *, private):
    """Serialize validated upload metadata. Mail never carries a public board."""
    fields = f'{total} {digest} {_metadata_token(name)} {_metadata_token(description)}'
    if private:
        return f'MFILESTART {fields}'
    if category:
        return f'FILESTARTIN {fields} {_metadata_token(category)}'
    return f'FILESTART {fields}'


def _legacy_upload_status(text, ident):
    """Accept only the requested upload's status line, even in a multi-line reply."""
    match = re.search(
        rf'^UPLOADSTATUS {ident} (ACTIVE|COMMITTED|CANCELLED) (\d+) (\d+) ([a-f0-9]{{64}})\r?$',
        text,
        re.M,
    )
    if not match:
        return None
    return dict(
        id=ident, state=match[1], received=int(match[2]), size=int(match[3]), sha256=match[4]
    )


async def resume_upload(bridge, ident, total, digest, *, private):
    """Check the BBS resume position under the caller's existing session lock."""
    if bridge.state.get('core_session_controls') == 1:
        result = await bridge.view('mail_upload' if private else 'upload_status', ident, 0)
        upload = result['data'].get('upload')
    else:
        prefix = 'MFILE' if private else 'FILE'
        result = await bridge.exchange(f'{prefix}STATUS {ident}')
        upload = _legacy_upload_status(result['text'], ident)
    if not upload:
        raise BridgeError(result['text'].strip())
    if (
        upload['id'] != ident
        or upload['state'] not in ('ACTIVE', 'COMMITTED')
        or upload['size'] != total
        or upload['sha256'] != digest
        or not 0 <= upload['received'] <= total
    ):
        raise BridgeError('Resume file differs or upload was cancelled')
    return upload


@dataclass(frozen=True)
class UploadPosition:
    ident: int
    received: int
    committed: bool


async def prepare_transfer(bridge, *, mail_attachment=False):
    """Keep active dialogues intact. Only a block upload can stay in the mail editor."""
    state = bridge.state
    mail_editor = (
        mail_attachment and state.get('editor_kind') == 109 and state.get('transfer_block')
    )
    if (state.get('editing') and not mail_editor) or any(
        state.get(key) for key in ('secret', 'chat', 'gather')
    ):
        raise BridgeError('Finish the current dialogue before transferring')
    if state.get('mail') and not state.get('editing'):
        await bridge.exchange('MAIL EXIT')


async def begin_upload(bridge, metadata, total, digest, *, private):
    """Resolve the starting position with the session locked, before publishing any resume ID."""
    await prepare_transfer(bridge, mail_attachment=private)
    start = upload_start(
        total, digest, metadata.name, metadata.description, metadata.category, private=private
    )
    if metadata.resume:
        upload = await resume_upload(bridge, metadata.resume, total, digest, private=private)
        return UploadPosition(metadata.resume, upload['received'], upload['state'] == 'COMMITTED')

    result = await bridge.exchange(start)
    match = re.search(r'^UPLOAD (\d+)\r?$', result['text'], re.M)
    if not match:
        raise BridgeError(result['text'].strip())
    return UploadPosition(int(match[1]), 0, False)


async def _send_chunks(bridge, path, status, prefix, disconnected):
    """Advance the resume offset and browser clock only on an exact acknowledgement."""
    ident = status['id']
    block = bool(bridge.state.get('transfer_block'))
    command = prefix + ('PUTBLOCK' if block else 'PUT')
    with open(path, 'rb') as source:
        source.seek(status['sent'])
        while chunk := source.read(65536 if block else 672):
            if disconnected is not None and disconnected():
                raise BridgeError(f'Upload interrupted; resume ID {ident}')
            result = await bridge.exchange(
                f'{command} {ident} {status["sent"]} ' + base64.b64encode(chunk).decode()
            )
            expected = f'RECEIVED {ident} {status["sent"] + len(chunk)}'
            if expected not in result['text'].splitlines():
                raise BridgeError(result['text'].strip())
            status['sent'] += len(chunk)
            bridge.last_browser = time.monotonic()


async def send_upload(bridge, path, status, digest, *, timeout, disconnected=None):
    """Send a staged file under the session lock. The caller retains both file and resume record."""
    prefix = 'MFILE' if status['kind'] == 'mail' else 'FILE'
    await _send_chunks(bridge, path, status, prefix, disconnected)
    status['phase'] = 'verifying'
    ident = status['id']
    result = await bridge.exchange(f'{prefix}FINISH {ident}', timeout=timeout)
    receipt = f'UPLOADED {ident} {status["expected"]} {digest}'
    if receipt not in result['text'].splitlines():
        raise BridgeError('Upload commit was not confirmed: ' + result['text'].strip())


@dataclass(frozen=True)
class DownloadSource:
    """Only a public file has a BBS ticket. Mail operations use the attachment ID."""

    ident: int
    size: int
    digest: str
    ticket: str | None = None


async def open_download(bridge, ident, *, private):
    """Read the BBS transfer metadata before the caller commits HTTP headers."""
    await prepare_transfer(bridge)
    if private:
        result = await bridge.exchange(f'MFILEMETA {ident}')
        match = re.search(rf'^FILE {ident} (\d+) ([a-f0-9]{{64}})\r?$', result['text'], re.M)
        if match:
            return DownloadSource(ident, int(match[1]), match[2])
    else:
        result = await bridge.exchange(f'FILEOPEN {ident}')
        match = re.search(
            r'^DOWNLOAD ([a-f0-9]{32}) (\d+) ([a-f0-9]{64})\r?$', result['text'], re.M
        )
        if match:
            return DownloadSource(ident, int(match[2]), match[3], match[1])
    raise BridgeError(result['text'].strip())


async def _download_chunk(bridge, source, offset, block):
    """Require the requested offset, attachment ID when present, and exact decoded length."""
    suffix = 'BLOCK' if block else ''
    if source.ticket:
        command = f'FILEFETCH{suffix} {source.ticket} {offset}'
        header = f'DOWNLOADDATA {offset}'
    else:
        command = f'MFILEGET{suffix} {source.ident} {offset}'
        header = f'FILEDATA {source.ident} {offset}'
    result = await bridge.exchange(command)
    match = re.search(rf'^{header} (\d+) ([A-Za-z0-9+/=]+|-)\r?$', result['text'], re.M)
    if not match:
        raise BridgeError('Download response invalid')
    chunk = base64.b64decode(match[2], validate=True) if match[2] != '-' else b''
    if not chunk or len(chunk) != int(match[1]) or offset + len(chunk) > source.size:
        raise BridgeError('Download length invalid')
    return chunk


async def stream_download(bridge, source, write):
    """Hold the last chunk until the digest and any public download receipt match."""
    offset = 0
    computed = hashlib.sha256()
    last = b''
    block = bool(bridge.state.get('transfer_block'))
    while offset < source.size:
        chunk = await _download_chunk(bridge, source, offset, block)
        computed.update(chunk)
        offset += len(chunk)
        bridge.last_browser = time.monotonic()
        if offset == source.size:
            last = chunk
        else:
            await write(chunk)
    if computed.hexdigest() != source.digest:
        raise BridgeError('Download digest mismatch')
    if source.ticket:
        receipt = await bridge.exchange(f'FILEDONE {source.ticket} {source.digest}')
        if f'DOWNLOADED {source.ident}' not in receipt['text'].splitlines():
            raise BridgeError('Download completion not confirmed')
    if last:
        await write(last)


async def abort_download(bridge, source):
    """A failed abort must not replace the transfer error with a second transport error."""
    if source.ticket and not bridge.closed:
        try:
            await bridge.exchange('FILEABORT ' + source.ticket)
        except (OSError, BridgeError):
            pass


class ResumeRecords:
    def __init__(self, spool, upstream):
        self.root = Path(spool) / 'resumes'
        self.root.mkdir(mode=0o700, exist_ok=True)
        if self.root.is_symlink():
            raise ValueError('Resume directory must not be a symlink')
        self.target = hashlib.sha256(f"{upstream['host']}:{upstream['port']}".encode()).hexdigest()[
            :16
        ]

    def path(self, state, kind, ident):
        if kind not in ('mail', 'public') or not 1 <= int(ident) <= MAX_RECORD_ID:
            raise ValueError('Invalid resume record')
        return self.root / f"{self.target}-{int(state['user'])}-{kind}-{int(ident)}.json"

    def save(self, state, record):
        record = {
            **record,
            'user': state['user'],
            'username': state['username'],
            'target': self.target,
        }
        destination = self.path(state, record['kind'], record['id'])
        fd, temp = tempfile.mkstemp(prefix='.resume-', dir=self.root)
        try:
            with os.fdopen(fd, 'w', encoding='utf-8') as f:
                json.dump(record, f, ensure_ascii=False)
                f.flush()
                os.fsync(f.fileno())
            os.replace(temp, destination)
        finally:
            Path(temp).unlink(missing_ok=True)

    def remove(self, state, kind, ident):
        self.path(state, kind, ident).unlink(missing_ok=True)

    def list(self, state):
        if not state.get('user'):
            return []
        records = []
        for path in self.root.glob(f"{self.target}-{int(state['user'])}-*.json"):
            if path.is_symlink():
                continue
            try:
                row = json.loads(path.read_text(encoding='utf-8'))
                if (
                    row.get('user') == state['user']
                    and row.get('username') == state['username']
                    and row.get('target') == self.target
                ):
                    records.append(row)
            except (OSError, ValueError):
                continue
        return records
