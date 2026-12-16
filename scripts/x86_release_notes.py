"""Verify the public notes accompanying the conditional x86 release set."""

import hashlib
from pathlib import Path


RELEASE_NOTES_FILENAME = "RELEASE-NOTES-v0.77-x86.md"
# Pin the complete reviewed UTF-8 Markdown. Searching for selected sentences
# would also match hidden text or a release note that later contradicts them.
_NOTES_SIZE = 1548
_NOTES_SHA256 = "b06227c0755afc442365454604e945c644b6918df256c1eed3b4d4837346ed63"


NOTE_PINS = {
    "0.77": (RELEASE_NOTES_FILENAME, _NOTES_SIZE, _NOTES_SHA256),
    "0.78": (
        "RELEASE-NOTES-v0.78-x86.md",
        1597,
        "718b1cb7ec98afa0520e5a6dd20a3042545faac07f5f4a7acdc343cedeeaf184",
    ),
}


def verify_release_notes(path, version):
    """Return metadata for the actual notes attached to the release."""
    if version not in NOTE_PINS:
        raise ValueError("No conditional 32-bit release notes approved for this version")
    path = Path(path)
    filename, size, expected = NOTE_PINS[version]
    if path.name != filename or path.is_symlink() or not path.is_file():
        raise ValueError("Missing or invalid public 32-bit release notes")

    with path.open("rb") as stream:
        data = stream.read(size + 1)
    digest = hashlib.sha256(data).hexdigest()
    if len(data) != size or digest != expected:
        raise ValueError("Public 32-bit release notes differ from the reviewed UTF-8 document")

    return {
        "filename": path.name,
        "size": len(data),
        "sha256": digest,
        "version": version,
        "opensuse_upgrade_from_0_76_4": "not-tested",
    }
