"""Real download journal tests; SQLite interception is a native POSIX path."""

from pathlib import Path
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
for sqlite in (False,) if sys.platform == 'win32' else (False, True):
    with tempfile.TemporaryDirectory(prefix='download-store-') as directory:
        args = [binary, directory]
        if sqlite:
            args.append(str(Path(directory) / 'authoritative.sqlite'))
        root = Path(directory)
        previous = root / "downloads.dat.retaining-0123456789abcdef"
        previous.write_bytes(b"previous failed replacement")
        subprocess.run(args, check=True, timeout=60)
        assert previous.read_bytes() == b"previous failed replacement"
        assert list(root.glob("downloads.dat.retaining-*")) == [previous]
