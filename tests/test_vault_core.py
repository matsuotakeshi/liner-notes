import pathlib
import struct
import subprocess
import sys
import tempfile

from test_vault_journal import entry, seal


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
