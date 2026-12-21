import pathlib
import subprocess
import sys
import tempfile

from test_vault_journal import entry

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
