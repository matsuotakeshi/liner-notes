"""Journal fixture primitives independent of the runtime and maintenance tools."""


def journal_checksum(data):
    """Return the 32-bit FNV-1a value for the exact bytes covered by a record."""
    checksum = 2166136261
    for byte in data:
        checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
    return checksum
