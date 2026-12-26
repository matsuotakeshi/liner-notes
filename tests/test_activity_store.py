"""Run real journal checks in a unique directory, independent of working tree."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())


def record(sequence, text, reserved=0, padding=0):
    """Build the disk format independently, checksumming even invalid fields."""
    header = struct.pack(
        "<B3sIIIQI",
        ord("G"),
        reserved.to_bytes(3, "little"),
        sequence,
        2,
        0,
        2**64 - 1,
        len(text),
    )
    data = (header + text).ljust(4091, b"\0") + bytes([padding])
    checksum = 2166136261
    for byte in data:
        checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
    return data + struct.pack("<I", checksum)


def check_replay(base):
    journal = base.with_suffix(".activity")
    first = b"LNACTV01" + record(1, b"first\r\n")

    def probe(tail, mode="damaged"):
        journal.write_bytes(first + tail)
        subprocess.run([binary, str(base), mode], check=True, timeout=30)
        assert journal.read_bytes() == first + tail

    text = b"x" * 2998 + b"\r\n"
    second = record(2, text)
    third = record(3, b"last\r\n")
    probe(second, "valid")
    probe(record(2, b"missing line ending") + third, "rejected")
    probe(second[:1])
    probe(second[:-1])
    probe(second[:-1] + bytes([second[-1] ^ 1]))
    probe(record(1, text))
    probe(third)
    for flag in (1, 256, 65536):
        probe(record(2, text, reserved=flag))
    probe(record(2, b"x" + text))
    probe(record(2, b"a\r\n\0b\r\n"))
    probe(record(2, text, padding=1) + third)


with tempfile.TemporaryDirectory(prefix="activity-store-") as directory:
    subprocess.run([binary, str(Path(directory) / "notes")], check=True)
    check_replay(Path(directory) / "probe")
    print("PASS: durable replay, record validation and rejected action boundaries")
