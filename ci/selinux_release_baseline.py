#!/usr/bin/env python3
"""Fetch the published v0.76.4 policy RPM for the disposable upgrade test."""

import argparse
import hashlib
from pathlib import Path
import tempfile
from urllib.request import urlopen


FILENAME = 'liner-notes-selinux-0.3.1-1.el10.noarch.rpm'
URL = 'https://github.com/matsuotakeshi/liner-notes/releases/download/v0.76.4/' + FILENAME
SIZE = 37359
SHA256 = '596a869775196f65dd17e9c2506791e71db090e1a36b6e828d74aca40960a6e9'


def verify(stream):
    data = stream.read(SIZE + 1)
    if len(data) != SIZE or hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError('Published v0.76.4 policy RPM size or SHA-256 mismatch')
    return data


def fetch(directory):
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / FILENAME
    if target.is_symlink():
        raise ValueError('Refusing a symlink as the baseline RPM')
    if target.exists():
        with target.open('rb') as stream:
            verify(stream)
        return target
    with urlopen(URL, timeout=60) as response:
        data = verify(response)
    # A failed transfer or local write must never become a cached RPM.
    with tempfile.TemporaryDirectory(dir=directory) as tempdir:
        staged = Path(tempdir) / FILENAME
        staged.write_bytes(data)
        staged.replace(target)
    return target


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    print(fetch(parser.parse_args().directory))
