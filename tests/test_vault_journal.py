"""Offline LNVLT001 replay, with independently sealed policy and file records."""

import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def seal(data):
    assert len(data) == 608
    return bytes(data) + hashlib.sha256(data).digest()


def event(tag, value=b'', *, number=1, actor=b'owner', at=2**32 + 7):
    data = bytearray(608)
    struct.pack_into('<c3xIQII', data, 0, tag.encode(), number, at, len(actor), len(value))
    data[24 : 24 + len(actor)] = actor
    data[104 : 104 + len(value)] = value
    return seal(data)


def entry(tag, number=1):
    data = bytearray(608)
    struct.pack_into('<c3xIIQ', data, 0, tag.encode(), number, 0, 2**32 + 3)
    data[20:52] = hashlib.sha256(b'').digest()
    struct.pack_into('<II', data, 52, 3, 4)
    data[60:63] = b'one'
    data[188:192] = b'file'
    data[444:449] = b'owner'
    struct.pack_into('<I', data, 524, 5)
    if tag in ('a', 'r'):
        struct.pack_into('<I', data, 528, 4)
        data[532:536] = b'Docs'
    return seal(data)


def audit(binary, folder, records, actions=None, *, header=b'LNVLT001'):
    path = folder / 'index.dat'
    data = header + b''.join(records)
    path.write_bytes(data)
    result = subprocess.run([binary, 'audit', folder], capture_output=True, timeout=30)
    assert path.read_bytes() == data
    if actions is None:
        assert result.returncode == 1 and result.stderr.strip() == b'STORAGE', result
        assert not result.stdout
        return
    assert result.returncode == 0, result
    lines = [line for line in result.stdout.decode().splitlines() if ' action=' in line]
    assert ''.join(line.split(' action=')[1][0] for line in lines) == actions, lines
    assert [int(line.split()[0]) for line in lines] == list(range(1, len(records) + 1))
    return lines


def index_framing(binary, folder):
    audit(binary, folder, [], '')
    for header in (b'', b'LNVLT00', b'LNVLT002', b'LNVLT00\0', b'LNVLT001\0'):
        audit(binary, folder, [], header=header)
    record = entry('A')
    audit(binary, folder, [record], 'A')
    audit(binary, folder, [record[:-1]])
    audit(binary, folder, [record + b'\0'])


def policies(binary, folder):
    base = event('B', b'-|all|none', number=0)
    guide = [event('i', b'5'), event('j', b'ab'), event('j', b'cde'), event('k')]
    meta = [event('n', b'Library'), event('o', b'operator'), event('v', b'MENU 7 32'), event('p')]
    audit(binary, folder, [base] + meta + guide + [base], 'BnovpijjkB')
    for records in (
        [event('B', b'-|all|none')],
        [event('B', b'child|all|none', number=0)],
        [base, event('n', number=2)],
        [base, event('v', b'MENU 07 32')],
        [base, event('p', b'short')],
        [base, event('j', b'a')],
        [base, event('k')],
        [base, guide[0]],
        [base, guide[0], event('n')],
        [base, guide[0], event('j', b'abcde', actor=b'other'), guide[-1]],
        [base, guide[0], event('j', b'abcdef'), guide[-1]],
        [base, guide[0], event('j', b'ab\x1bcd'), guide[-1]],
        [base, guide[0], guide[1], guide[-1]],
    ):
        audit(binary, folder, records)


def board_fields(binary, folder):
    root = event('B', b'-|all|none', number=0)
    for tag, limit in (('n', 80), ('o', 79)):
        exact = b'a' * (limit - 3) + '名'.encode()
        audit(binary, folder, [root, event(tag, exact), event(tag)], 'B' + tag * 2)
        for invalid in (exact + b'x', exact[:-1], b'x\t', b'x\0y'):
            audit(binary, folder, [root, event(tag, invalid)])
        for number in (0, 2):
            audit(binary, folder, [root, event(tag, exact, number=number)])
    encoded = b'a' * 32 + b' ' + b'b' * 64
    audit(binary, folder, [root, event('p', encoded), event('p')], 'Bpp')
    for invalid in (encoded[:-1], encoded + b'x', encoded.replace(b' ', b'-')):
        audit(binary, folder, [root, event('p', invalid)])


def layouts(binary, folder):
    """Accept canonical v events and preserve their payload in compacted indexes."""
    policy = b'-|all|none'
    root = event('B', policy, number=0)
    for i, value in enumerate((b'BOARD 0 0', b'MENU 4294967295 1000000')):
        audit(binary, folder, [root, event('v', value)], 'Bv')
        output = folder / f'layout-{i}.dat'
        args = [binary, 'compact-index', folder, output]
        subprocess.run(args, check=True, capture_output=True, timeout=30)
        expected = event('B', policy, number=0, actor=b'snapshot', at=0)
        expected += event('v', value, actor=b'snapshot', at=0)
        assert output.read_bytes() == b'LNVLT001' + expected

    for value in (
        b'board 0 0',
        b'BOARD 4294967296 0',
        b'BOARD -1 0',
        b'BOARD +1 0',
        b'BOARD 1 1000001',
        b'MENU 1 01',
        b'MENU  1 0',
        b'MENU 1\t0',
        b'MENU 1 0 ',
        b'MENU 1',
    ):
        audit(binary, folder, [root, event('v', value)])


def guide_replay(binary, folder):
    root = event('B', b'-|all|none', number=0)
    child = event('B', b'Docs|all|none', number=0)
    start = event('i', b'3')
    end = event('k')
    # A snapshot may split UTF-8 across rows. Validate the complete text at commit.
    split = [event('j', b'\xe3'), event('j', b'\x81'), event('j', b'\x82')]
    clear = [event('i', b'0', number=2), event('k', number=2)]
    path = folder / 'index.dat'
    data = b'LNVLT001' + b''.join([root, child, start, *split, end, *clear])
    path.write_bytes(data)
    result = subprocess.run([binary, 'audit', folder], capture_output=True, timeout=30, check=True)
    assert path.read_bytes() == data
    # Each audit line carries its own raw fragment. Only the concatenation is UTF-8.
    lines = [line for line in result.stdout.splitlines() if b' action=' in line]
    assert [line.split(b' action=')[1][0] for line in lines] == list(b'BBijjjkik')
    assert b''.join(line.split(b' -> ')[1] for line in lines[3:6]).decode() == 'あ'
    audit(binary, folder, [root, start, event('j', b'\r\n\t'), end], 'Bijk')
    full = [event('j', b'x' * 240)] * 34
    audit(
        binary,
        folder,
        [root, event('i', b'8192'), *full, event('j', b'x' * 32), end],
        'Bi' + 'j' * 35 + 'k',
    )
    for records in (
        [event('i', b'8193'), *full, event('j', b'x' * 33), end],
        [event('i', b'3x'), event('j', b'abc'), end],
        [start, start, *split, end],
        [start, event('j', b''), *split, end],
        [start, event('j', b'abc', number=2), end],
        [start, *split, event('k', number=2)],
        [start, *split, event('k', actor=b'other')],
        [start, *split, event('k', b'x')],
        [start, event('j', b'\xe3\x81x'), end],
        [start, event('j', b'a\x7fb'), end],
        [start, *split, end, end],
    ):
        audit(binary, folder, [root, child, *records])


def files(binary, folder):
    add = entry('A')
    reserve = entry('R')
    protocol = event('Q', b'ZMODEM')
    changes = [
        event('C', b'New'),
        event('H'),
        event('E', b'text'),
        event('S'),
        event('O', b'next'),
        event('N', b'two'),
        event('T', b'1'),
        event('F'),
    ]
    lines = audit(binary, folder, [entry('a')] + changes, 'ACHESONTF')
    assert 'time=4294967299 action=A actor=owner' in lines[0]
    assert 'time=4294967303 action=C actor=owner category=Docs -> New' in lines[1]
    for i, change in ((3, 'file -> text'), (5, 'owner -> next'), (6, 'one -> two')):
        assert lines[i].endswith(change)
    audit(binary, folder, [add, entry('D')], 'AD')
    audit(
        binary,
        folder,
        [reserve, protocol, event('P'), entry('r', 2), event('X', number=2)],
        'RQPRX',
    )
    padded = bytearray(event('H')[:608])
    padded[-1] = 1
    for records in (
        [add[:-1]],
        [add[:-1] + bytes([add[-1] ^ 1])],
        [add, seal(padded)],
        [add, add],
        [add, event('Z')],
        [add, event('C', b'New', actor=b'')],
        [add, event('E', b'file')],
        [add, event('N', b'a/b')],
        [add, event('T', b'2')],
        [add, event('S')],
        [add, event('H'), event('C', b'New')],
        [add, event('F'), event('S')],
        [add, event('P')],
        [reserve, event('P', actor=b'other')],
        [reserve, event('X'), event('P')],
        [reserve, event('Q', b'a' * 12)],
    ):
        audit(binary, folder, records)


def file_properties(binary, folder):
    """Check property-specific limits and distinguish the category sentinel from text."""
    add = entry('A')
    for tag, size in (('E', 240), ('O', 79), ('N', 100)):
        value = b'x' * (size - 3) + 'あ'.encode()
        audit(binary, folder, [add, event(tag, value)], 'A' + tag)
        audit(binary, folder, [add, event(tag, value + b'x')])
        audit(binary, folder, [add, event(tag, value[:-1])])
        audit(binary, folder, [add, event(tag, b'-')], 'A' + tag)

    audit(binary, folder, [add, event('E'), event('T', b'1'), event('T', b'0')], 'AETT')
    for tag, value in (
        ('N', b''),
        ('N', b'..'),
        ('O', b''),
        ('O', b'a\nb'),
        ('T', b''),
        ('T', b'01'),
        ('C', b'-'),
        ('Q', b'-'),
        ('?', b'1'),
    ):
        audit(binary, folder, [add, event(tag, value)])


def record_fields(binary, folder):
    # Recompute the checksum so malformed fields exercise canonical replay.
    def changed(row, offset, data):
        payload = bytearray(row[:608])
        payload[offset : offset + len(data)] = data
        return seal(payload)

    add = entry('a')
    for offset, length in ((52, 101), (56, 241), (524, 80), (528, 49)):
        audit(binary, folder, [changed(add, offset, struct.pack('<I', length))])
    for offset in (61, 189, 445, 533):
        audit(binary, folder, [changed(add, offset, b'\0')])
    audit(binary, folder, [changed(add, 607, b'x')])
    audit(binary, folder, [changed(entry('A'), 532, b'x')])
    edit = event('E', b'x' * 240, actor=b'a' * 79)
    audit(binary, folder, [add, edit], 'AE')
    for invalid in (
        changed(edit, 16, struct.pack('<I', 80)),
        changed(edit, 20, struct.pack('<I', 241)),
        changed(edit, 25, b'\0'),
        changed(edit, 105, b'\0'),
        edit[:-1] + bytes([edit[-1] ^ 1]),
    ):
        audit(binary, folder, [add, invalid])


def compact_index(binary, folder, path, output, data):
    path.write_bytes(data)
    args = [binary, 'compact-index', folder, output]
    subprocess.run(args, check=True, capture_output=True, timeout=30)
    assert path.read_bytes() == data
    return args


def sparse_snapshot(binary, folder):
    # A numeric walk to the high-water mark cannot finish in the timeout.
    # Preserve both pending IDs across the gap, ignoring intervening metadata.
    last = 0x7FFFFFFE
    source = [
        entry('R', 2),
        entry('a', last - 1),
        event('H', number=last - 1),
        event('F', number=last - 1),
        entry('R', last),
    ]
    expected = b'LNVLT001' + b''.join(
        [
            source[0],
            source[1],
            event('F', number=last - 1, actor=b'snapshot', at=0),
            source[-1],
        ]
    )
    path = folder / 'index.dat'
    output = folder / 'sparse.dat'
    for data in (b'LNVLT001' + b''.join(source), expected):
        compact_index(binary, folder, path, output, data)
        assert output.read_bytes() == expected
        output.unlink()


def snapshot_records():
    def saved(tag, value=b'', number=1):
        return event(tag, value, number=number, actor=b'snapshot', at=0)

    # A three-byte character spans two 236-byte snapshot fragments.
    guide = b'x' * 235 + b'\xe3\x81\x82' + b'yz'
    policy = b'-|all|none'
    password = b'a' * 32 + b' ' + b'b' * 64
    records = [
        event('B', policy, number=0),
        event('n', b'old'),
        event('n', b'Manuals'),
        event('v', b'BOARD 8 23'),
        event('p', password),
        event('o', b'moderator'),
        event('i', b'240'),
        event('j', guide),
        event('k'),
        entry('A'),
        event('H'),
        event('F'),
        entry('r', 3),
        event('Q', b'YMODEM', number=3),
        event('P', number=3),
        event('O', b'new', number=3),
        event('T', b'1', number=3),
        event('H', number=3),
        entry('R', 4),
        event('X', number=4),
        entry('R', 5),
    ]
    expected = [
        saved('B', policy, 0),
        saved('n', b'Manuals'),
        saved('o', b'moderator'),
        saved('p', password),
        saved('v', b'BOARD 8 23'),
        saved('i', b'240'),
        saved('j', guide[:236]),
        saved('j', guide[236:]),
        saved('k'),
        entry('A'),
        saved('F'),
        entry('r', 3),
        saved('Q', b'YMODEM', 3),
        event('P', number=3),
        saved('O', b'new', 3),
        saved('T', b'1', 3),
        saved('H', number=3),
        entry('R', 4),
        event('X', number=4, at=0),
        entry('R', 5),
    ]
    return records, expected


def snapshot(binary, folder):
    records, expected = snapshot_records()
    path = folder / 'index.dat'
    output = folder / 'copy.dat'
    for source in (records, expected):
        data = b'LNVLT001' + b''.join(source)
        args = compact_index(binary, folder, path, output, data)
        assert output.read_bytes() == b'LNVLT001' + b''.join(expected)
        assert subprocess.run(args, capture_output=True, timeout=30).returncode == 1
        assert output.read_bytes() == b'LNVLT001' + b''.join(expected)
        output.unlink()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as root:
        tool = Path(sys.argv[1]).resolve()
        index_framing(tool, Path(root))
        policies(tool, Path(root))
        board_fields(tool, Path(root))
        layouts(tool, Path(root))
        guide_replay(tool, Path(root))
        files(tool, Path(root))
        file_properties(tool, Path(root))
        record_fields(tool, Path(root))
        snapshot(tool, Path(root))
        sparse_snapshot(tool, Path(root))
    print('PASS: vault journal metadata, multipart guides, legacy files, uploads and audit history')
