"""Shared checks for the two offline Solaris authenticated Door experiments."""

from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import tempfile
from unittest.mock import patch

from liner_test_paths import ROOT


SOURCE_SHA = 'a' * 40
BOUNDARY = {
    'solaris_door_boundary.py': 'ci/solaris_door_boundary.py',
    'solaris_door_identity_probe.c': 'tests/solaris_door_identity_probe.c',
}
JAIL = {
    **BOUNDARY,
    'solaris_door_jail.py': 'ci/solaris_door_jail.py',
    'solaris_door_jail_probe.c': 'tests/solaris_door_jail_probe.c',
}


def check_preparation(case, fixture, sources):
    """Check a fresh bundle and confirm preparation never replaces an existing one."""
    with tempfile.TemporaryDirectory() as temporary:
        out = fixture.prepare(Path(temporary) / 'bundle', SOURCE_SHA)
        manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
        case.assertEqual(manifest['source_sha'], SOURCE_SHA)
        case.assertEqual(set(manifest['sha256']), set(sources))
        case.assertEqual({p.name for p in out.iterdir()}, {*sources, 'manifest.json'})
        for name, relative in sources.items():
            data = (out / name).read_bytes()
            case.assertEqual(data, (ROOT / relative).read_bytes(), name)
            digest = hashlib.sha256(data).hexdigest()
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


@contextmanager
def changed_file(path, data):
    """Restore the prepared bytes before trying the next independent failure."""
    original = path.read_bytes()
    try:
        path.write_bytes(data)
        yield
    finally:
        path.write_bytes(original)


def invalid_manifests(manifest):
    for name in manifest['sha256']:
        hashes = manifest['sha256'].copy()
        del hashes[name]
        yield f'missing {name}', dict(manifest, sha256=hashes)
    extra = {**manifest['sha256'], 'unexpected.py': 'a' * 64}
    yield 'extra file', dict(manifest, sha256=extra)
    yield 'branch instead of SHA', dict(manifest, source_sha='main')


def check_rejections(case, fixture, out, names):
    """A successful check must cover every file, including the entry point itself."""
    for name in names:
        source = out / name
        with (
            case.subTest(changed=name),
            changed_file(source, source.read_bytes() + b'/* changed */'),
            case.assertRaisesRegex(ValueError, 'Bundle (checksum|digest) mismatch'),
        ):
            fixture.verify_bundle()

    path = out / 'manifest.json'
    manifest = json.loads(path.read_text(encoding='utf-8'))
    for reason, invalid in invalid_manifests(manifest):
        with (
            case.subTest(manifest=reason),
            changed_file(path, json.dumps(invalid).encode('utf-8')),
            case.assertRaises(ValueError),
        ):
            fixture.verify_bundle()
