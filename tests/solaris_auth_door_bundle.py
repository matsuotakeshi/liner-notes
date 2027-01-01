"""Shared checks for the two offline Solaris authenticated Door experiments."""

from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import tempfile
from unittest.mock import patch


SOURCE_SHA = 'a' * 40


def check_preparation(case, fixture, names):
    """Check a fresh bundle and confirm preparation never replaces an existing one."""
    with tempfile.TemporaryDirectory() as temporary:
        out = fixture.prepare(Path(temporary) / 'bundle', SOURCE_SHA)
        manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
        case.assertEqual(manifest['source_sha'], SOURCE_SHA)
        case.assertEqual(set(manifest['sha256']), set(names))
        for name in names:
            digest = hashlib.sha256((out / name).read_bytes()).hexdigest()
            case.assertEqual(manifest['sha256'][name], digest)
        with case.assertRaises(FileExistsError):
            fixture.prepare(out, SOURCE_SHA)
        bad = Path(temporary) / 'bad'
        with case.assertRaises(ValueError):
            fixture.prepare(bad, 'main')
        case.assertFalse(bad.exists())


@contextmanager
def simulated_install(fixture, entry):
    """Verify temporary payloads only. Native ownership checks are tested separately."""
    with tempfile.TemporaryDirectory() as temporary:
        out = fixture.prepare(Path(temporary) / 'bundle', SOURCE_SHA).resolve()
        with (
            patch.object(fixture, 'INSTALL', out),
            patch.object(fixture, '__file__', str(out / entry)),
            patch.object(fixture, 'trusted'),
        ):
            yield out
