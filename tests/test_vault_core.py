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


with tempfile.TemporaryDirectory() as d:
    p = pathlib.Path(d)
    (p / "source").write_bytes(b"independent core")
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), str(p / "vault"), str(p / "source")], check=True
    )

    # Preserve the reader's byte limit even for comments. A final LF is optional.
    limits = p / 'quota' / 'limits.conf'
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
        subprocess.run(
            [str(pathlib.Path(sys.argv[1]).resolve()), option, str(limits.parent)],
            check=True,
            timeout=30,
        )

    # An independently sealed index keeps this boundary test free of 257 syncs.
    folder = p / 'scan'
    folder.mkdir(mode=0o700)
    records = [entry('A', number) for number in range(1, 257)] + [entry('a', 257)]
    index = b'LNVLT001' + b''.join(records)
    (folder / 'index.dat').write_bytes(index)
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), '--scan-limit', str(folder)],
        check=True,
        timeout=30,
    )
    assert (folder / 'index.dat').read_bytes() == index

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
    (folder / 'index.dat').write_bytes(index)
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), '--category-windows', str(folder)],
        check=True,
        timeout=30,
    )
    assert (folder / 'index.dat').read_bytes() == index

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
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), '--sparse', str(folder)],
        check=True,
        timeout=30,
    )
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

    # A committed upload can be renamed and reassigned. Replay must commit
    # under the original uploader before switching to the current owner.
    folder = p / 'reassigned'
    folder.mkdir(mode=0o700)
    changed = (
        index
        + event('N', b'new', number=4097, actor=b'admin')
        + event('O', b'new-owner', number=4097, actor=b'admin')
    )
    (folder / 'index.dat').write_bytes(changed)
    subprocess.run(
        [str(pathlib.Path(sys.argv[1]).resolve()), '--sparse', str(folder)],
        check=True,
        timeout=30,
    )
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
