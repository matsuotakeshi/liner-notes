#!/usr/bin/env python3
"""Compute a conservative SHA-256 over every tracked source blob at a commit.

This fingerprints tracked source only. It does not attest toolchains, external
inputs, commit-dependent builds, workflow provenance, or artifact integrity.
A matching value alone MUST NOT authorize reuse.
"""
import hashlib
from pathlib import Path
import re
import subprocess

SHA = re.compile(r'[0-9a-f]{40}\Z')


def source_fingerprint(repo, commit):
    if not isinstance(commit, str) or not SHA.fullmatch(commit):
        raise ValueError('A full lowercase commit SHA is required')
    repo = str(Path(repo))
    try:
        subprocess.check_output(['git', '-C', repo, 'cat-file', '-e', commit + '^{commit}'],
                                stderr=subprocess.PIPE)
        tree = subprocess.check_output(['git', '-C', repo, 'ls-tree', '-r', '-z', '--full-tree', commit],
                                       stderr=subprocess.PIPE)
    except subprocess.CalledProcessError as exc:
        raise ValueError('Commit or tree is unavailable') from exc
    entries = []
    for entry in tree.split(b'\0'):
        if not entry:
            continue
        try:
            header, path = entry.split(b'\t', 1)
            mode, kind, oid = header.split(b' ')
        except ValueError as exc:
            raise ValueError('Invalid tree entry') from exc
        if kind != b'blob' or mode not in (b'100644', b'100755', b'120000') or not path:
            raise ValueError('Unsupported tracked input')
        entries.append((path, mode, oid))
    entries.sort()
    digest = hashlib.sha256(b'liner-notes-full-git-tree-v1\0')
    process = subprocess.Popen(['git', '-C', repo, 'cat-file', '--batch'], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    try:
        for path, mode, oid in entries:
            process.stdin.write(oid + b'\n')
            process.stdin.flush()
            fields = process.stdout.readline(256).rstrip(b'\n').split(b' ')
            if len(fields) != 3 or fields[0] != oid or fields[1] != b'blob':
                raise ValueError('Tracked blob is unavailable')
            try:
                size = int(fields[2])
            except ValueError as exc:
                raise ValueError('Invalid blob size') from exc
            if size < 0:
                raise ValueError('Invalid blob size')
            blob_hash = hashlib.sha256()
            remaining = size
            while remaining:
                chunk = process.stdout.read(min(1024 * 1024, remaining))
                if not chunk:
                    raise ValueError('Truncated tracked blob')
                blob_hash.update(chunk)
                remaining -= len(chunk)
            if process.stdout.read(1) != b'\n':
                raise ValueError('Invalid tracked blob boundary')
            digest.update(len(path).to_bytes(8, 'big'))
            digest.update(path)
            digest.update(mode + b'\0')
            digest.update(size.to_bytes(8, 'big'))
            digest.update(blob_hash.digest())
    finally:
        process.stdin.close()
        process.stdout.close()
        process.wait()
    if process.returncode:
        raise ValueError('Git blob reader failed')
    return digest.hexdigest()
