"""Identify configuration and help files a pkg downgrade can leave unregistered."""

import hashlib
import stat
from itertools import chain
from pathlib import Path, PurePosixPath


ROOTS = (PurePosixPath('/usr/local/etc/liner-notes'), PurePosixPath('/usr/local/share/liner-notes'))


def sample_files(manifest):
    """Read one-argument Ports @sample declarations in the two application trees."""
    if (manifest['name'], manifest['origin'], manifest['prefix']) != (
        'liner-notes',
        'comms/liner-notes',
        '/usr/local',
    ):
        raise ValueError('Unexpected fixture package')
    files = manifest['files']
    result = {}
    for script in manifest['lua_scripts']['post-install']:
        words = script.partition('\n')[0].split()
        if len(words) != 3 or words[:2] != ['--', 'args:']:
            continue
        relative = PurePosixPath(words[2])
        path = PurePosixPath(manifest['prefix']) / relative
        if relative.is_absolute() or '..' in relative.parts or path.suffix != '.sample':
            continue
        if not any(root in path.parents for root in ROOTS):
            continue
        entry = files[str(path)]
        result[str(path)] = entry['sum'] if isinstance(entry, dict) else entry
    return result


def rollback_samples(old, candidate, read_member):
    """Only candidate bytes that the installed old package cannot recognize."""
    previous = sample_files(old)
    expected = {}
    for sample, checksum in sample_files(candidate).items():
        if checksum == previous.get(sample):
            continue
        target = sample.removesuffix('.sample')
        if target in old['files'] or target in candidate['files']:
            raise ValueError('Sample destination also belongs to a package payload')
        data = read_member(sample)
        signature = (len(data), hashlib.sha256(data).hexdigest())
        expected[target] = signature
        if sample not in old['files']:
            expected[sample] = signature
    return expected


def package_directories(*manifests):
    """An empty directory after deletion must still have a package origin."""
    result = set(ROOTS)
    for manifest in manifests:
        for field in ('directories', 'files'):
            for name in manifest[field]:
                path = PurePosixPath(name)
                if not any(root in path.parents or root == path for root in ROOTS):
                    continue
                if field == 'directories':
                    result.add(path)
                result.update(path.parents)
    return result


def validate_retained_tree(path, edits, samples, directories):
    """Never follow or archive an unclassified entry in a package configuration tree."""
    remaining = {name for name in edits if path in Path(name).parents}
    for item in chain((path,), path.rglob('*')):
        info = item.lstat()
        if stat.S_ISDIR(info.st_mode):
            if (
                PurePosixPath(item.as_posix()) not in directories
                or info.st_uid != 0
                or info.st_mode & 0o022
            ):
                raise ValueError('Unsafe retained configuration directory')
            continue
        if (
            not stat.S_ISREG(info.st_mode)
            or info.st_nlink != 1
            or info.st_uid != 0
            or info.st_mode & 0o7022
        ):
            raise ValueError('Unsafe retained configuration file')
        name = str(item)
        if name in edits:
            remaining.remove(name)
            uid, gid, mode, expected = edits[name]
            if (info.st_uid, info.st_gid, stat.S_IMODE(info.st_mode)) != (uid, gid, mode):
                raise ValueError('Operator file metadata changed')
        elif name in samples:
            size, expected = samples[name]
            if info.st_size != size or info.st_gid != 0 or info.st_mode & 0o111:
                raise ValueError('Candidate sample metadata changed')
        else:
            raise ValueError('Unclassified retained configuration file')
        with item.open('rb') as stream:
            actual = hashlib.file_digest(stream, 'sha256').hexdigest()
        if actual != expected:
            raise ValueError('Retained configuration content changed')
    if remaining:
        raise ValueError('Expected an ordinary retained operator file')


def check_other_owners(paths, registered):
    roots = set(map(PurePosixPath, paths))
    for name in registered:
        entry = PurePosixPath(name)
        if entry in roots or not roots.isdisjoint(entry.parents):
            raise ValueError('Another installed package owns a fixture path')
