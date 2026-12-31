import pathlib
import struct
import subprocess
import sys
import tempfile

from test_vault_journal import entry, event, seal


def category_entry(number, name):
    if not name:
        return entry('A', number)
    data = bytearray(entry('A', number)[:608])
    data[0] = ord('a')
    struct.pack_into('<I', data, 528, len(name))
    data[532 : 532 + len(name)] = name
    return seal(data)


def check_standalone(root):
    (root / "source").write_bytes(b"independent core")
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), str(root / "vault"), str(root / "source")],
        check=True,
    )


def run_index_check(option, folder):
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), option, str(folder)],
        check=True,
        timeout=30,
    )


def check_quota_limits(root):
    # Preserve the reader's byte limit even for comments. A final LF is optional.
    limits = root / 'quota' / 'limits.conf'
    limits.parent.mkdir(mode=0o700)
    (limits.parent / 'index.dat').write_bytes(b'LNVLT001')
    for data, valid in (
        (b'\r\n# limits\r\nmax_files=2000\r\nmax_events=10000', True),
        (b'#' + b'x' * 157 + b'\nmax_bytes=123\n', True),
        (b'#' + b'x' * 158 + b'\n', False),
        (b' # not a comment\n', False),
        (b'max_bytes=123\n# comment\nmax_bytes=123\n', False),
    ):
        limits.write_bytes(data)
        option = '--limits' if valid else '--bad-limits'
        run_index_check(option, limits.parent)


def check_read_only_index(option, folder, index):
    (folder / 'index.dat').write_bytes(index)
    run_index_check(option, folder)
    assert (folder / 'index.dat').read_bytes() == index


def check_scan_limit(folder):
    # An independently sealed index keeps this boundary test free of 257 syncs.
    records = [entry('A', number) for number in range(1, 257)] + [entry('a', 257)]
    index = b'LNVLT001' + b''.join(records)
    check_read_only_index('--scan-limit', folder, index)


def check_category_windows(folder):
    names = [b''] * 512 + [
        b'Z',
        b'',
        b'Y',
        b'Z',
        b'X',
        b'W',
        b'V',
        b'U',
        b'T',
        b'S',
        b'S',
        b'z',
        b'Z',
    ]
    index = b'LNVLT001' + b''.join(category_entry(i, name) for i, name in enumerate(names, 1))
    check_read_only_index('--category-windows', folder, index)


def check_sparse_pages(folder):
    records = [
        category_entry(number, bytes([letter]))
        for number, letter in zip((2, 17, 37, 43, 100, 155, 169), b'ABCDEFG')
    ]
    records.extend(
        [
            category_entry(180, b'Hidden'),
            event('H', number=180),
            entry('R', 200),
            category_entry(201, b'H'),
            category_entry(256, b'I'),
            category_entry(257, b'I'),
            category_entry(600, b'Last'),
        ]
    )
    index = b'LNVLT001' + b''.join(records)
    check_read_only_index('--sparse-pages', folder, index)


def check_visible_pages(folder):
    # The same visible entries straddle the numeric page boundary whether
    # the index chooses a sparse event walk or scans every slot.
    for dense in (False, True):
        records = [
            event('B', name, number=0)
            for name in (b'-|all|all', b'Docs|all|all', b'Private|none|none')
        ]
        records.extend([entry('a', 1), event('H'), entry('r', 2)])
        if dense:
            records.extend(category_entry(i, b'Private') for i in range(3, 256))
        records.extend(
            [
                category_entry(257, b'Private'),
                entry('a', 258),
                entry('a', 512),
                entry('a', 513),
                entry('a', 514),
                event('H', number=514),
                category_entry(810, b'Private'),
            ]
        )
        index = b'LNVLT001' + b''.join(records)
        check_read_only_index('--visible-pages', folder, index)


def check_sparse_snapshot(folder):
    # The same sparse range must survive a snapshot without renumbering files.
    boards = [b'-|all|all', b'Docs|all|all']
    records = [
        entry('a', 1),
        entry('A', 4096),
        event('Q', b'COPY', number=4096),
        event('T', b'1', number=4096),
        entry('r', 4097),
        event('P', number=4097),
        entry('a', 4098),
        event('H', number=4098),
        entry('R', 4099),
        event('X', number=4099),
        entry('r', 4100),
    ]
    index = b'LNVLT001' + b''.join(event('B', b, number=0) for b in boards) + b''.join(records)
    (folder / 'index.dat').write_bytes(index)
    run_index_check('--sparse', folder)
    saved = []
    for i, policy in enumerate(boards, 1):
        saved.append(event('B', policy, number=0, actor=b'snapshot', at=0))
        saved.append(event('v', b'BOARD 0 0', number=i, actor=b'snapshot', at=0))
    records[2] = event('Q', b'COPY', number=4096, actor=b'snapshot', at=0)
    records[3] = event('T', b'1', number=4096, actor=b'snapshot', at=0)
    records[7] = event('H', number=4098, actor=b'snapshot', at=0)
    records[9] = event('X', number=4099, at=0)
    assert (folder / 'index.dat').read_bytes() == index
    assert (folder / 'copy.dat').read_bytes() == b'LNVLT001' + b''.join(saved + records)
    return index, saved, records


def check_board_metadata(root, index, saved, records):
    # Board metadata may arrive in any order. Snapshots keep the final values
    # in replay order and skip cleared fields without skipping the layout.
    extra = []
    expected_boards = list(saved)
    optional = [('n', b'Library'), ('o', b'staff'), ('p', b'0' * 32 + b' ' + b'1' * 64)]
    guide = [('i', b'5'), ('j', b'guide'), ('k', b'')]
    for mask in range(8):
        board = 3 + mask
        policy = f'Docs/sub{mask}|all|none'.encode()
        extra.append(event('B', policy, number=0))
        expected_boards.append(event('B', policy, number=0, actor=b'snapshot', at=0))
        for tag, value in guide:
            extra.append(event(tag, value, number=board))
        layout = ('v', f'BOARD {mask} 1'.encode())
        extra.append(event(*layout, number=board))
        for bit, (tag, value) in reversed(list(enumerate(optional))):
            extra.append(event(tag, value, number=board))
            if not mask & (1 << bit):
                extra.append(event(tag, number=board))
        kept = [item for bit, item in enumerate(optional) if mask & (1 << bit)]
        for tag, value in [*kept, layout, *guide]:
            expected_boards.append(event(tag, value, number=board, actor=b'snapshot', at=0))
    metadata = root / 'metadata'
    metadata.mkdir(mode=0o700)
    source = index + b''.join(extra)
    (metadata / 'index.dat').write_bytes(source)
    run_index_check('--sparse', metadata)
    assert (metadata / 'index.dat').read_bytes() == source
    snapshot = b'LNVLT001' + b''.join(expected_boards + records)
    assert (metadata / 'copy.dat').read_bytes() == snapshot


def check_reassigned_upload(root, index, saved, records):
    # A committed upload can be renamed and reassigned. Replay must commit
    # under the original uploader before switching to the current owner.
    folder = root / 'reassigned'
    folder.mkdir(mode=0o700)
    changed = (
        index
        + event('N', b'new', number=4097, actor=b'admin')
        + event('O', b'new-owner', number=4097, actor=b'admin')
    )
    (folder / 'index.dat').write_bytes(changed)
    run_index_check('--sparse', folder)
    reservation = bytearray(entry('r', 4097)[:608])
    reservation[60:63] = b'new'
    expected = [
        *saved,
        *records[:4],
        seal(reservation),
        event('P', number=4097),
        event('O', b'new-owner', number=4097, actor=b'snapshot', at=0),
        *records[6:],
    ]
    assert (folder / 'index.dat').read_bytes() == changed
    assert (folder / 'copy.dat').read_bytes() == b'LNVLT001' + b''.join(expected)
    return changed, reservation


def check_late_protocol(root, changed, reservation, saved, records):
    # A late protocol must precede the outcome on replay. Preserve only the
    # last label, including for cancelled and still active reservations.
    folder = root / 'late-protocol'
    folder.mkdir(mode=0o700)
    source = (
        changed
        + event('Q', b'RETRY', number=4097)
        + event('Q', b'ZMODEM', number=4097)
        + event('Q', b'XMODEM', number=4099)
        + event('Q', b'YMODEM', number=4100)
        + event('T', b'1', number=4097, actor=b'admin')
    )
    (folder / 'index.dat').write_bytes(source)
    run_index_check('--sparse', folder)
    expected = [
        *saved,
        *records[:4],
        seal(reservation),
        event('Q', b'ZMODEM', number=4097, actor=b'snapshot', at=0),
        event('P', number=4097),
        event('O', b'new-owner', number=4097, actor=b'snapshot', at=0),
        event('T', b'1', number=4097, actor=b'snapshot', at=0),
        *records[6:9],
        event('Q', b'XMODEM', number=4099, actor=b'snapshot', at=0),
        *records[9:],
        event('Q', b'YMODEM', number=4100, actor=b'snapshot', at=0),
    ]
    assert (folder / 'index.dat').read_bytes() == source
    assert (folder / 'copy.dat').read_bytes() == b'LNVLT001' + b''.join(expected)


def check_snapshots(root, folder):
    index, saved, records = check_sparse_snapshot(folder)
    check_board_metadata(root, index, saved, records)
    changed, reservation = check_reassigned_upload(root, index, saved, records)
    check_late_protocol(root, changed, reservation, saved, records)


with tempfile.TemporaryDirectory() as temporary:
    root = pathlib.Path(temporary)
    check_standalone(root)
    check_quota_limits(root)

    folder = root / 'scan'
    folder.mkdir(mode=0o700)
    check_scan_limit(folder)
    check_category_windows(folder)
    check_sparse_pages(folder)
    check_visible_pages(folder)
    check_snapshots(root, folder)
