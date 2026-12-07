"""Verify the public notes accompanying the v0.77 conditional x86 release set."""
import hashlib
from pathlib import Path


RELEASE_NOTES_FILENAME = "RELEASE-NOTES-v0.77-x86.md"
# Pin the complete reviewed UTF-8 Markdown. Searching for selected sentences
# would also match hidden text or a release note that later contradicts them.
_NOTES_SIZE = 1548
_NOTES_SHA256 = "b06227c0755afc442365454604e945c644b6918df256c1eed3b4d4837346ed63"


def verify_release_notes(path, version):
    """Return metadata for the actual notes attached to the release."""
    if version != "0.77":
        raise ValueError("No conditional 32-bit release notes approved for this version")
    path = Path(path)
    if path.name != RELEASE_NOTES_FILENAME or path.is_symlink() or not path.is_file():
        raise ValueError("Missing or invalid public 32-bit release notes")

    with path.open("rb") as stream:
        data = stream.read(_NOTES_SIZE + 1)
    digest = hashlib.sha256(data).hexdigest()
    if len(data) != _NOTES_SIZE or digest != _NOTES_SHA256:
        raise ValueError("Public 32-bit release notes differ from the reviewed UTF-8 document")

    return {
        "filename": path.name,
        "size": len(data),
        "sha256": digest,
        "version": version,
        "opensuse_upgrade_from_0_76_4": "not-tested",
    }
