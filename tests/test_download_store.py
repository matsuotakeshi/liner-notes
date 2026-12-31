"""Real download journal tests; SQLite interception is a native POSIX path."""

from pathlib import Path
import subprocess
import sys
import tempfile


def check_record_count(binary, prefix, mode, expected_records):
    with tempfile.TemporaryDirectory(prefix=prefix) as directory:
        subprocess.run([binary, directory, mode], check=True, timeout=60)
        assert (Path(directory) / "downloads.dat").stat().st_size == 8 + expected_records * 4096


def check_prior_replacement(binary, sqlite):
    with tempfile.TemporaryDirectory(prefix="download-store-") as directory:
        args = [binary, directory]
        if sqlite:
            args.append(str(Path(directory) / "authoritative.sqlite"))
        root = Path(directory)
        previous = root / "downloads.dat.retaining-0123456789abcdef"
        previous.write_bytes(b"previous failed replacement")
        subprocess.run(args, check=True, timeout=60)
        assert previous.read_bytes() == b"previous failed replacement"
        assert list(root.glob("downloads.dat.retaining-*")) == [previous]


def check_blocked_replacement(binary):
    with tempfile.TemporaryDirectory(prefix="download-blocked-") as directory:
        subprocess.run([binary, directory, "--blocked-replacement"], check=True, timeout=60)
        root = Path(directory)
        assert (root / "downloads.dat").stat().st_size == 8 + 3 * 4096
        (candidate,) = root.glob("downloads.dat.retaining-*")
        data = candidate.read_bytes()
        assert len(data) == 8 + 2 * 4096 and data[:8] == b"LNDOWN01"
        assert data[8:9] == b"S" and data[8 + 4096 : 9 + 4096] == b"d"


binary = str(Path(sys.argv[1]).resolve())
check_record_count(binary, "download-policy-", "--policy-change", 7)
check_record_count(binary, "download-replay-", "--replay", 3)
for sqlite in (False,) if sys.platform == "win32" else (False, True):
    check_prior_replacement(binary, sqlite)
check_blocked_replacement(binary)
