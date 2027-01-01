"""Controlled-clock connection-ledger checks without real-time sleeps."""

import pathlib
import subprocess
import sys
import tempfile


def run(binary):
    with tempfile.TemporaryDirectory(prefix="userlog-unit-") as directory:
        root = pathlib.Path(directory)
        previous = root / "ledger.userlog.retaining-0123456789abcdef"
        previous.write_bytes(b"previous failed replacement")
        subprocess.run(
            [str(pathlib.Path(binary).resolve()), str(root / "ledger")],
            check=True,
        )
        assert previous.read_bytes() == b"previous failed replacement"
        assert list(root.glob("ledger.userlog.retaining-*")) == [previous]


if __name__ == '__main__':
    run(sys.argv[1])
