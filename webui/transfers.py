"""Upload commands and private resume metadata. File bytes and permissions remain owned by the BBS."""

import base64
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import tempfile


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
            category = base64.b64decode(
                headers['X-File-Board-Encoded'], validate=True
            ).decode('utf-8')
        if category == '-':
            category = ''
        resume = int(headers.get('X-Upload-Resume', '0'))
        if not 0 <= resume <= 2147483646:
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
        if kind not in ('mail', 'public') or not 1 <= int(ident) <= 2147483646:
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
