#!/usr/bin/env python3
"""Validate and export a Liner notes activity/chat/user/download/catalog journal as JSON lines."""

import argparse
import json
import struct
from pathlib import Path


def _decode_record(row, expected_sequence):
    if len(row) != 4096:
        raise ValueError('Truncated journal')
    h = 2166136261
    for b in row[:-4]:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    seq, actor, target, stamp, size = struct.unpack_from('<IIIQI', row, 4)
    if (
        h != struct.unpack_from('<I', row, 4092)[0]
        or seq != expected_sequence
        or size > 3000
        or any(row[1:4])
        or any(row[28 + size : 4092])
    ):
        raise ValueError('Invalid journal record')
    text = row[28 : 28 + size].decode('utf-8')
    return dict(sequence=seq, kind=chr(row[0]), actor=actor, target=target, time=stamp, text=text)


def export(path):
    with Path(path).open('rb') as f:
        magic = f.read(8)
        if magic not in (
            b'LNACTV01',
            b'LNCHAT01',
            b'LNUSER01',
            b'LNDOWN01',
            b'LNCAT001',
            b'LNSIG001',
        ):
            raise ValueError('Unknown journal')
        sequence = 0
        while row := f.read(4096):
            sequence += 1
            yield _decode_record(row, sequence)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('journal')
    a = p.parse_args()
    for item in export(a.journal):
        print(json.dumps(item, ensure_ascii=False))
