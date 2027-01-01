#!/usr/bin/env python3
"""Restricted off-host archive receiver. Run as a dedicated unprivileged user.

Install with a forced SSH command or a wrapper permitting this program only;
its private directory is fixed, never supplied by the client.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import sys
from deploy_policy import HEX64, TARGETS, digest_file, machine_identity, require

STORE = Path('/var/lib/liner-notes-release-backups')


def _backup_target(meta, root):
    require(set(meta) == {'id', 'sha256', 'size'}, 'Invalid backup metadata')
    require(
        any(
            re.fullmatch(re.escape(target) + r'-[1-9][0-9]*-[0-9a-f]{40}', meta['id'])
            for target in TARGETS
        )
        and HEX64.fullmatch(meta['sha256']),
        'Invalid backup identity',
    )
    require(type(meta['size']) is int and 0 < meta['size'] <= 16 * 1024**4, 'Invalid backup size')
    require(
        root.is_dir() and not root.is_symlink() and not root.stat().st_mode & 0o077,
        'Backup directory must be private',
    )
    target = root / (meta['id'] + '.tar')
    if target.exists():
        require(
            not target.is_symlink()
            and target.stat().st_size == meta['size']
            and digest_file(target) == meta['sha256'],
            'Backup identity already has different content',
        )
    return target


def _copy_archive(stream, output, size):
    digest, count = hashlib.sha256(), 0
    while True:
        data = stream.read(1024 * 1024)
        if not data:
            break
        count += len(data)
        require(count <= size, 'Backup exceeds declared size')
        digest.update(data)
        output.write(data)
    output.flush()
    os.fsync(output.fileno())
    return count, digest


def receive(meta, stream, root=STORE):
    target = _backup_target(meta, root)
    temporary = root / (meta['id'] + '.incoming')
    created = False
    try:
        with temporary.open('xb') as output:
            created = True
            os.chmod(temporary, 0o600)
            # Consume and verify retries too, even if the target already matches.
            count, digest = _copy_archive(stream, output, meta['size'])
        require(
            count == meta['size'] and digest.hexdigest() == meta['sha256'],
            'Backup transfer checksum mismatch',
        )
        if not target.exists():
            os.link(temporary, target)
        temporary.unlink()
        require(digest_file(target) == meta['sha256'], 'Stored backup checksum mismatch')
        return meta
    finally:
        if created and temporary.exists():
            temporary.unlink()


if __name__ == '__main__':
    try:
        args = sys.argv[1:]
        if os.environ.get('SSH_ORIGINAL_COMMAND'):
            original = shlex.split(os.environ['SSH_ORIGINAL_COMMAND'])
            require(
                len(original) == 2 and original[0] == '/usr/local/libexec/liner-notes-backup-store',
                'Only the backup receiver is allowed',
            )
            require(not args, 'Forced-command receiver takes no process arguments')
            args = original[1:]
        require(len(args) == 1, 'One metadata argument required')
        os.umask(0o077)
        identity = machine_identity()
        result = receive(json.loads(args[0]), sys.stdin.buffer)
        print(json.dumps(dict(result, machine_id=identity), sort_keys=True))
    except Exception:
        print('{"result":"backup-rejected"}')
        raise SystemExit(1)
